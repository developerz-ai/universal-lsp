#include "engine/core/beneath.hpp"
#include "engine/workspace/defaults.hpp"
#include "workspace/dir_reader.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <sys/attr.h>
#endif

#include <cerrno>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::workspace::detail {
namespace {

using DirHandle = core::Handle<DIR, closedir>;

core::IoError io_error(const std::string& what, const std::string& path, int err) {
    return core::IoError("workspace::walk", what + " '" + path + "': " + std::strerror(err),
                         "check permissions; the entry is skipped and reported, never fatal");
}

std::int64_t mtime_ns(const struct stat& st) {
#if defined(__APPLE__)
    const timespec& ts = st.st_mtimespec;
#else
    const timespec& ts = st.st_mtim;
#endif
    return (static_cast<std::int64_t>(ts.tv_sec) * 1'000'000'000) + ts.tv_nsec;
}

EntryKind kind_of_mode(mode_t mode) {
    if (S_ISREG(mode)) {
        return EntryKind::file;
    }
    if (S_ISDIR(mode)) {
        return EntryKind::directory;
    }
    return S_ISLNK(mode) ? EntryKind::symlink : EntryKind::other;
}

#if defined(__APPLE__)
// The stored name of the entry `name` in the directory `parent`. ATTR_CMN_NAME
// returns it as a length-prefixed attrreference: one fixed-cost query, no shared
// directory offset, and no Unicode folding (HFS+/APFS normalize names their own
// way). Autofs and other filesystems may refuse the query; then the caller does
// not know the stored spelling and fstatat's answer stands.
bool stored_name_matches(int parent, const char* name, std::string_view wanted) {
    struct AttrBuf {
        std::uint32_t length;
        attrreference_t ref;
        // A name can be NAME_MAX characters long and take three bytes each in
        // UTF-8. The query must be able to answer for every name it is asked
        // about, or a long name would silently bypass the spelling check.
        char bytes[NAME_MAX * 3 + 1];
    } buffer{};

    attrlist attrs{};
    attrs.bitmapcount = ATTR_BIT_MAP_COUNT;
    attrs.commonattr = ATTR_CMN_NAME;
    buffer.length = sizeof buffer;
    if (::getattrlistat(parent, name, &attrs, &buffer, buffer.length, FSOPT_NOFOLLOW) != 0) {
        return true;
    }
    // attr_dataoffset and attr_length are signed on both compilers. Convert
    // once, after rejecting negatives, so the bounds check is unsigned and
    // AppleClang's -Wsign-conversion stays quiet.
    const auto offset = buffer.ref.attr_dataoffset;
    const auto raw_length = buffer.ref.attr_length;
    if (offset < 0 || raw_length < 0) {
        return true; // a malformed answer is no answer
    }
    const auto start = static_cast<std::uint64_t>(static_cast<std::int64_t>(offset));
    auto length = static_cast<std::uint64_t>(static_cast<std::int64_t>(raw_length));
    const auto size = static_cast<std::uint64_t>(static_cast<std::int64_t>(buffer.length));
    if (start > size || length > size - start) {
        return true;
    }
    const char* stored =
        reinterpret_cast<const char*>(&buffer.ref) + static_cast<std::size_t>(start);
    // getattrlist counts the terminating NUL in attr_length. Strip it before
    // comparing, or no name would ever match and every file would look renamed.
    if (length > 0 && stored[static_cast<std::size_t>(length) - 1] == '\0') {
        --length;
    }
    return wanted == std::string_view(stored, static_cast<std::size_t>(length));
}

// `fstatat` resolves a stale spelling on a case-insensitive volume. Check the
// components of the named path against the names their parents store, so
// `src/a.c` goes stale with `src` -> `Src` too. `parent` is the directory
// holding the first component, never a filesystem root: directories above the
// named path carry the caller's spelling, not an index key. If a filesystem
// cannot answer a query, fstatat's answer stands.
bool spelling_is_current(int parent, const char* path) {
    const std::string_view whole(path);
    std::size_t begin = 0;
    int directory = parent;
    core::UniqueFd opened;
    for (;;) {
        const std::size_t slash = whole.find('/', begin);
        const std::string_view part = whole.substr(begin, slash - begin);
        if (part.empty() || part == "." || part == "..") {
            return true; // not a name to compare
        }
        if (part.find('\0') != std::string_view::npos) {
            return false;
        }
        const std::string name(part);
        if (!stored_name_matches(directory, name.c_str(), part)) {
            return false;
        }
        if (slash == std::string_view::npos) {
            return true;
        }
        // Comparing names needs search permission, not permission to list the directory.
        opened = core::open_beneath(directory, name, O_SEARCH);
        if (!opened.valid()) {
            return true;
        }
        directory = opened.get();
        begin = slash + 1;
    }
}
#endif // __APPLE__

core::Result<std::optional<PathInfo>> stat_at(int directory, const char* path) {
    struct stat st {};

    if (::fstatat(directory, path, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT || errno == ENOTDIR) {
            return std::optional<PathInfo>();
        }
        return core::fail(io_error("cannot stat", path, errno));
    }
    return std::optional<PathInfo>(PathInfo{
        kind_of_mode(st.st_mode), FileStat{static_cast<std::uint64_t>(st.st_size), mtime_ns(st),
                                           static_cast<std::uint64_t>(st.st_ino)}});
}

} // namespace

core::Result<std::optional<PathInfo>> stat_path(const std::filesystem::path& path) {
    return stat_at(AT_FDCWD, path.c_str());
}

/// An index key is workspace-relative. Only its components may go stale: the
/// workspace root and all directories above it were named by the user, and on
/// a case-insensitive volume their spelling need not match the volume's. Every
/// component below the root is compared, including a file's leaf, because a
/// case-only rename leaves the old key answering to fstatat.
core::Result<std::optional<PathInfo>> stat_in(const RootHandle& root, const std::string& rel) {
    const auto found = stat_at(root.fd.get(), rel.c_str());
#if defined(__APPLE__)
    if (found && found.value() && !rel.empty() && rel.front() != '/') {
        if (!spelling_is_current(root.fd.get(), rel.c_str())) {
            return std::optional<PathInfo>();
        }
    }
#else
    (void)root;
    (void)rel;
#endif
    return found;
}

struct DirReader::State {
    DirHandle dir;
    std::string rel;
};

core::Result<RootHandle> RootHandle::open(const std::filesystem::path& root) {
    const int fd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        return core::fail(io_error("cannot open workspace root", root.string(), errno));
    }
    RootHandle handle;
    handle.path = root;
    handle.fd = core::UniqueFd(fd);
    return handle;
}

DirReader::DirReader(std::unique_ptr<State> state) : state_(std::move(state)) {}

DirReader::~DirReader() = default;

DirReader::DirReader(DirReader&& other) noexcept = default;

core::Result<DirReader> DirReader::open(const RootHandle& root, const std::string& rel) {
    const std::string at = rel.empty() ? std::string(".") : rel.substr(0, rel.size() - 1);
    core::UniqueFd fd = core::open_beneath(root.fd.get(), at, O_RDONLY | O_DIRECTORY);
    DIR* dir = fd.valid() ? ::fdopendir(fd.get()) : nullptr;
    if (dir == nullptr) {
        return core::fail(io_error("cannot open directory", rel, errno));
    }
    static_cast<void>(fd.release()); // the DIR owns it now
    auto state = std::make_unique<State>();
    state->dir = DirHandle(dir);
    state->rel = rel;
    return DirReader(std::move(state));
}

core::Result<std::optional<std::string>> DirReader::read_gitignore() {
    // O_NONBLOCK: a FIFO of that name would otherwise hold the walk until somebody
    // writes to it.
    const core::UniqueFd fd(::openat(::dirfd(state_->dir.get()), ".gitignore",
                                     O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    if (!fd.valid()) {
        if (errno == ENOENT || errno == ELOOP) {
            return std::optional<std::string>();
        }
        return core::fail(io_error("cannot read", state_->rel + ".gitignore", errno));
    }

    struct stat info {};

    if (::fstat(fd.get(), &info) != 0) {
        return core::fail(io_error("cannot read", state_->rel + ".gitignore", errno));
    }
    if (!S_ISREG(info.st_mode)) {
        return std::optional<std::string>(); // a directory, a FIFO: no rules, as git has it
    }
    if (static_cast<std::uint64_t>(info.st_size) > max_index_bytes) {
        return core::fail(io_error("cannot read", state_->rel + ".gitignore", EFBIG));
    }
    std::string text;
    char buffer[8192];
    for (;;) {
        const ssize_t n = ::read(fd.get(), buffer, sizeof buffer);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return core::fail(io_error("cannot read", state_->rel + ".gitignore", errno));
        }
        if (n == 0) {
            return std::optional<std::string>(std::move(text));
        }
        text.append(buffer, static_cast<std::size_t>(n));
    }
}

core::Result<std::optional<DirEntry>> DirReader::next() {
    for (;;) {
        errno = 0;
        const dirent* ent = ::readdir(state_->dir.get());
        if (ent == nullptr) {
            if (errno != 0) {
                return core::fail(io_error("cannot list directory", state_->rel, errno));
            }
            return std::optional<DirEntry>();
        }
        const std::string_view name(ent->d_name);
        if (name == "." || name == "..") {
            continue;
        }
        DirEntry entry{std::string(name), EntryKind::other};
        switch (ent->d_type) {
        case DT_REG:
            entry.kind = EntryKind::file;
            break;
        case DT_DIR:
            entry.kind = EntryKind::directory;
            break;
        case DT_LNK:
            entry.kind = EntryKind::symlink;
            break;
        case DT_UNKNOWN: { // some filesystems (XFS v4, some FUSE) do not fill d_type

            struct stat st {};

            if (::fstatat(::dirfd(state_->dir.get()), ent->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                continue; // vanished between readdir and stat
            }
            entry.kind = kind_of_mode(st.st_mode);
            break;
        }
        default:
            break;
        }
        return std::optional<DirEntry>(std::move(entry));
    }
}

core::Result<std::optional<FileStat>> DirReader::stat(const DirEntry& entry) {
    struct stat st {};

    if (::fstatat(::dirfd(state_->dir.get()), entry.name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT) {
            return std::optional<FileStat>();
        }
        return core::fail(io_error("cannot stat", state_->rel + entry.name, errno));
    }
    return std::optional<FileStat>(FileStat{static_cast<std::uint64_t>(st.st_size), mtime_ns(st),
                                            static_cast<std::uint64_t>(st.st_ino)});
}

} // namespace ulsp::workspace::detail
