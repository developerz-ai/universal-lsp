// Which file a name leads to on Linux and macOS, and how it gets another one, over nothing that is
// there.
#ifndef ULSP_ENGINE_SRC_EDIT_FILE_NAMES_POSIX_HPP
#define ULSP_ENGINE_SRC_EDIT_FILE_NAMES_POSIX_HPP

#if !defined(_WIN32)
#include "engine/core/handles.hpp"
#include "staged_swap.hpp"

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <system_error>

#if defined(__linux__)
#include <linux/fs.h>
#include <sys/syscall.h>
#endif

namespace ulsp::edit::detail {

/// Which file `path` is, of a link the link itself; nullopt: none.
inline std::optional<FileId> file_id(const fs::path& path) {
    struct stat info {};

    if (::lstat(path.c_str(), &info) != 0) {
        return std::nullopt;
    }
    return FileId{static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino)};
}

/// Whether another name than `path` leads to the file too.
inline bool has_other_name(const fs::path& path) {
    struct stat info {};

    return ::lstat(path.c_str(), &info) == 0 && info.st_nlink > 1;
}

/// Whose staging directory it is, by its name.
inline long own_process() {
    return ::getpid();
}

inline bool runs(long process) {
    return ::kill(static_cast<pid_t>(process), 0) == 0 || errno == EPERM;
}

/// Moves an entry to where nothing may be; each path is relative to the directory before it.
inline std::error_code move_new(int from, const char* old_name, int to, const char* new_name) {
#if defined(__linux__)
    int refused =
        static_cast<int>(::syscall(SYS_renameat2, from, old_name, to, new_name, RENAME_NOREPLACE));
#elif defined(__APPLE__)
    int refused = ::renameatx_np(from, old_name, to, new_name, RENAME_EXCL);
#else
    int refused = -1;
    errno = ENOSYS;
#endif
    if (refused != 0 && (errno == ENOSYS || errno == EINVAL || errno == ENOTSUP)) {
        struct stat there {};

        refused = ::linkat(from, old_name, to, new_name, 0);
        if (refused == 0) {
            ::unlinkat(from, old_name, 0); // two names of one file: the other is what counts
        } else if (::fstatat(to, new_name, &there, AT_SYMLINK_NOFOLLOW) == 0) {
            errno = EEXIST;
        } else { // neither (exFAT on macOS): what comes since that look is replaced
            refused = ::renameat(from, old_name, to, new_name);
        }
    }
    return refused == 0 ? std::error_code{} : std::error_code{errno, std::system_category()};
}

inline std::error_code move_new(const fs::path& from, const fs::path& to) {
    return move_new(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str());
}

/// Gives the file at `from` the name `to` as well. Throws IoError where no other way is better.
inline Link link_new(const fs::path& from, const fs::path& to) {
    if (::linkat(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), 0) == 0) {
        return Link::made;
    }
    switch (errno) {
    case EEXIST:
        return Link::taken;
    case EXDEV:
        return Link::across;
    case EPERM:
    case EMLINK:
    case ENOSYS:
    case ENOTSUP:
#if EOPNOTSUPP != ENOTSUP
    case EOPNOTSUPP:
#endif
        return Link::none;
    default:
        cannot("create", to, errno, space_fix);
    }
}

/// Why the file at `path` could not be renamed: here a process that has it open is in nobody's way.
inline std::error_code rename_refused(const fs::path& /*path*/) {
    return {};
}

/// Brings the names in `directory` to the disk.
inline void settle_names(const fs::path& directory) {
    const core::UniqueFd dir(::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (dir.valid()) {
        static_cast<void>(::fsync(dir.get()));
    }
}

} // namespace ulsp::edit::detail

#endif // !defined(_WIN32)

#endif // ULSP_ENGINE_SRC_EDIT_FILE_NAMES_POSIX_HPP
