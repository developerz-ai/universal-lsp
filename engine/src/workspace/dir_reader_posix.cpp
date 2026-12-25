#include "engine/core/beneath.hpp"
#include "engine/workspace/defaults.hpp"
#include "workspace/dir_reader.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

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
// A volume may be case-insensitive without folding the bytes of a name to ASCII
// lowercase (HFS+ and APFS normalize Unicode differently). Match a stale spelling
// against the directory entry exactly as far as the name's own bytes go, then
// require that `wanted` and `listed` differ only in ASCII letter case.
bool same_leaf_ignoring_ascii_case(std::string_view wanted, std::string_view listed) {
    if (wanted.size() != listed.size()) {
        return false;
    }
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        const unsigned char a = static_cast<unsigned char>(wanted[i]);
        const unsigned char b = static_cast<unsigned char>(listed[i]);
        const unsigned char folded_a =
            (a >= 'A' && a <= 'Z') ? static_cast<unsigned char>(a - 'A' + 'a') : a;
        const unsigned char folded_b =
            (b >= 'A' && b <= 'Z') ? static_cast<unsigned char>(b - 'A' + 'a') : b;
        if (folded_a != folded_b) {
            return false;
        }
    }
    return true;
}

// `fstatat` resolves the requested spelling even on a case-insensitive volume.
// Readdir the parent so a stale leaf is reported as absent; intermediate
// components are directory names that were already resolved on the way here.
// If the parent cannot be opened or listed, fstatat's answer stands.
// Only macOS needs this: Linux filesystems are case-sensitive, and scanning the
// parent on every stat turns a fixed-cost query into one that grows per file.
bool leaf_spelling_differs(int directory, const char* path) {
    const std::string_view whole(path);
    const std::size_t slash = whole.rfind('/');
    const std::string_view leaf = whole.substr(slash == std::string_view::npos ? 0 : slash + 1);
    if (leaf.empty() || leaf == "." || leaf == "..") {
        return false;
    }

    core::UniqueFd parent;
    if (slash == std::string_view::npos) {
        parent = core::UniqueFd(::dup(directory));
    } else {
        const std::string dir(whole.substr(0, slash));
        // stat_path also gets absolute paths (a workspace root joined to a
        // relative one). open_beneath resolves names below a directory and
        // cannot open an absolute one, so open that parent by its own name.
        parent = dir.front() == '/'
                     ? core::UniqueFd(::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC))
                     : core::open_beneath(directory, dir, O_RDONLY | O_DIRECTORY);
    }
    if (!parent.valid()) {
        return false; // fstatat reported the path; its parent may since have gone
    }
    DIR* stream = ::fdopendir(parent.get());
    if (stream == nullptr) {
        return false;
    }
    static_cast<void>(parent.release()); // the DIR owns it now
    const DirHandle dir(stream);

    bool mismatch = false;
    for (;;) {
        errno = 0;
        const dirent* ent = ::readdir(dir.get());
        if (ent == nullptr) {
            return mismatch;
        }
        const std::string_view listed(ent->d_name);
        if (leaf == listed) {
            return false; // both spellings exist on a case-sensitive volume
        }
        if (same_leaf_ignoring_ascii_case(leaf, listed)) {
            mismatch = true;
        }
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
#if defined(__APPLE__)
    if (leaf_spelling_differs(directory, path)) {
        return std::optional<PathInfo>();
    }
#endif
    return std::optional<PathInfo>(PathInfo{
        kind_of_mode(st.st_mode), FileStat{static_cast<std::uint64_t>(st.st_size), mtime_ns(st),
                                           static_cast<std::uint64_t>(st.st_ino)}});
}

} // namespace

core::Result<std::optional<PathInfo>> stat_path(const std::filesystem::path& path) {
    return stat_at(AT_FDCWD, path.c_str());
}

core::Result<std::optional<PathInfo>> stat_in(const RootHandle& root, const std::string& rel) {
    return stat_at(root.fd.get(), rel.c_str());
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
