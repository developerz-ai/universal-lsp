// core::OwnedDir on POSIX: every entry reached with the *at() calls on the held
// descriptor, so no path is resolved again after `open` checked it.
#if !defined(_WIN32)

#include "engine/core/owned_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "owned_read.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <exception>
#include <string>
#include <type_traits>

#if defined(__APPLE__)
#include <sys/acl.h>

#include <memory>
#endif

namespace ulsp::core {
namespace {

namespace fs = std::filesystem;

#if defined(__APPLE__)
/// Whether an extended ACL on `directory` allows anything to anyone. The mode bits
/// say nothing of it: a 0700 directory can still grant another account write
/// access. As engine/src/watch/marker_dir.cpp: what an entry allows, one that may
/// rewrite the list could widen, so no allowing entry is trusted; entries that
/// only deny, as macOS puts on a home directory, take nothing from the mode bits.
/// Unknown is refused.
bool acl_allows(int directory) noexcept {
    errno = 0;
    const std::unique_ptr<std::remove_pointer_t<acl_t>, decltype([](acl_t a) { ::acl_free(a); })>
        acl(::acl_get_fd_np(directory, ACL_TYPE_EXTENDED));
    if (acl == nullptr) {
        return errno != ENOENT; // ENOENT: no extended ACL at all
    }
    acl_entry_t entry = nullptr;
    for (int which = ACL_FIRST_ENTRY; ::acl_get_entry(acl.get(), which, &entry) == 0;
         which = ACL_NEXT_ENTRY) {
        acl_tag_t tag{};
        if (::acl_get_tag_type(entry, &tag) != 0 || tag != ACL_EXTENDED_DENY) {
            return true;
        }
    }
    return false;
}
#endif

} // namespace

std::optional<OwnedDir> OwnedDir::open(const fs::path& path) {
    OwnedDir dir(path);
    dir.handle_ = UniqueFd(::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));

    struct stat st {};

    // On Linux a POSIX ACL's named entries are capped by its mask, which is what
    // the group bits of st_mode show: 0022 clear means no ACL entry can write.
    if (!dir.handle_.valid() || ::fstat(dir.handle_.get(), &st) != 0 || !S_ISDIR(st.st_mode) ||
        st.st_uid != ::geteuid() || (st.st_mode & 0022U) != 0) {
        return std::nullopt;
    }
#if defined(__APPLE__)
    if (acl_allows(dir.handle_.get())) {
        return std::nullopt;
    }
#endif
    return dir;
}

std::vector<std::string>
OwnedDir::regular_files(const std::function<bool(std::string_view)>& wanted) const {
    std::vector<std::string> names;
    // A listing of its own: closedir closes the descriptor it is given.
    UniqueFd listing(::openat(handle_.get(), ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    DIR* const raw = listing.valid() ? ::fdopendir(listing.get()) : nullptr;
    if (raw == nullptr) {
        return names;
    }
    (void)listing.release();
    const Handle<DIR, ::closedir> entries(raw);
    while (const dirent* entry = ::readdir(entries.get())) {
        const std::string_view name(entry->d_name);
        if (!wanted(name)) {
            continue;
        }

        struct stat st {};

        if (::fstatat(handle_.get(), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISREG(st.st_mode)) {
            names.emplace_back(name);
        }
    }
    std::ranges::sort(names);
    return names;
}

std::optional<std::string> OwnedDir::read(std::string_view name, std::size_t max_bytes) const {
    if (!detail::child_name(name)) {
        return std::nullopt;
    }
    // O_NONBLOCK: a FIFO with no writer opens at once; read_open refuses it.
    const UniqueFd file(::openat(handle_.get(), std::string(name).c_str(),
                                 O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    return file.valid() ? detail::read_open(file.get(), max_bytes, Part::head) : std::nullopt;
}

void OwnedDir::remove(std::string_view name) const noexcept {
    try {
        if (detail::child_name(name)) {
            (void)::unlinkat(handle_.get(), std::string(name).c_str(), 0); // gone already: fine
        }
    } catch (const std::exception&) {
        return; // no memory for a name: removed at the next prune
    }
}

void OwnedDir::replace(std::string_view name, std::string_view text) const {
    if (!detail::child_name(name)) {
        throw IoError("core::OwnedDir", "'" + std::string(name) + "' is not a name in a directory",
                      "pass one name, with no separator");
    }
    const std::string staged = detail::staged_name(name);
    UniqueFd file(::openat(handle_.get(), staged.c_str(),
                           O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    bool done = file.valid();
    for (std::string_view rest = text; done && !rest.empty();) {
        const ssize_t put = ::write(file.get(), rest.data(), rest.size());
        if (put < 0 && errno == EINTR) {
            continue;
        }
        done = put > 0;
        rest.remove_prefix(done ? static_cast<std::size_t>(put) : 0U);
    }
    done = done && file.close() &&
           ::renameat(handle_.get(), staged.c_str(), handle_.get(), std::string(name).c_str()) == 0;
    if (!done) {
        remove(staged);
        throw IoError("core::OwnedDir",
                      "cannot replace '" + path_to_utf8(path_ / path_from_utf8(name)) + "'",
                      "make its directory writable, and free space on its disk");
    }
}

} // namespace ulsp::core

#endif // !defined(_WIN32)
