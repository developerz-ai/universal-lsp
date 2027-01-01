// Which file a name leads to on Linux and macOS, and how it gets another one, over nothing that is
// there.
#ifndef ULSP_ENGINE_SRC_EDIT_FILE_NAMES_POSIX_HPP
#define ULSP_ENGINE_SRC_EDIT_FILE_NAMES_POSIX_HPP

#if !defined(_WIN32)
#include "engine/core/beneath.hpp"
#include "engine/core/handles.hpp"
#include "staged_swap.hpp"

#include <fcntl.h>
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
#include <linux/magic.h>
#include <signal.h>
#include <sys/statfs.h>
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

/// The same with its size and when it was last written.
inline Held held_of(const struct stat& info) {
#if defined(__APPLE__)
    const timespec written = info.st_mtimespec;
#else
    const timespec written = info.st_mtim;
#endif
    return {static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino),
            static_cast<std::uint64_t>(info.st_size), static_cast<std::uint64_t>(written.tv_sec),
            static_cast<std::uint64_t>(written.tv_nsec)};
}

inline std::optional<Held> held_at(const fs::path& path) {
    struct stat info {};

    return ::lstat(path.c_str(), &info) == 0 ? std::optional(held_of(info)) : std::nullopt;
}

#if defined(__linux__)
/// Whether the open file `file` is on a server. What such a disk answers to a lease is whether the
/// server has promised this machine to tell of a writer, and not whether there is one.
inline bool is_on_server(int file) {
    struct statfs disk {};

    if (::fstatfs(file, &disk) != 0) {
        return false;
    }
    switch (static_cast<std::uint32_t>(disk.f_type)) {
    case NFS_SUPER_MAGIC:
    case SMB_SUPER_MAGIC:
    case 0xFF534D42U: // CIFS and SMB2: newer than some headers
    case 0xFE534D42U:
        return true;
    default:
        return false;
    }
}
#endif

/// Whether a process that has the file `path` open may still write to it. Of a file that is out of
/// its place nobody gets a new handle, so a no stays one. Only Linux tells it, by a lease that it
/// gives for no file which is open so, and not on every disk: elsewhere the answer is no.
inline bool is_open_for_writing(const fs::path& path) {
#if defined(__linux__)
    const core::UniqueFd file(::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
    // Who opens it while the lease is held is made to wait, and this process gets a signal: one
    // that ends nobody, as the usual one would.
    if (!file.valid() || ::fcntl(file.get(), F_SETSIG, SIGURG) != 0) {
        return false;
    }
    if (::fcntl(file.get(), F_SETLEASE, F_RDLCK) != 0) {
        return errno == EAGAIN && !is_on_server(file.get());
    }
    ::fcntl(file.get(), F_SETLEASE, F_UNLCK);
#else
    static_cast<void>(path);
#endif
    return false;
}

/// Whether another name than `path` leads to the file too.
inline bool has_other_name(const fs::path& path) {
    struct stat info {};

    return ::lstat(path.c_str(), &info) == 0 && info.st_nlink > 1;
}

/// The directory `dir`, reached from `root` by directories alone, whatever took the place of one of
/// them since it was looked at: what is done by this handle is done there and nowhere else. Where
/// `root` is empty, `dir` as the path has it. Empty, with errno set: it cannot be entered so.
inline core::UniqueFd open_dir(const fs::path& root, const fs::path& dir) {
    constexpr int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
    if (root.empty()) {
        return core::UniqueFd(::open(dir.c_str(), flags));
    }
    const core::UniqueFd top(::open(root.c_str(), flags));
    return top.valid() ? core::open_beneath(top.get(), dir.lexically_relative(root), flags)
                       : core::UniqueFd();
}

/// The same, or IoError.
inline core::UniqueFd enter_dir(const fs::path& root, const fs::path& dir) {
    auto opened = open_dir(root, dir);
    if (!opened.valid()) {
        cannot("enter", dir, errno, way_fix);
    }
    return opened;
}

/// Makes the directory `path`. std::errc::file_exists: something has the name.
inline std::error_code make_dir(const fs::path& root, const fs::path& path, Made whose) {
    const auto in = open_dir(root, path.parent_path());
    const mode_t mode = whose == Made::own ? S_IRWXU : S_IRWXU | S_IRWXG | S_IRWXO;
    if (!in.valid() || ::mkdirat(in.get(), path.filename().c_str(), mode) != 0) {
        return {errno, std::system_category()};
    }
    return {};
}

/// Removes the directory `path` if nothing is in it.
inline std::error_code remove_dir(const fs::path& root, const fs::path& path) {
    const auto in = open_dir(root, path.parent_path());
    if (!in.valid() || ::unlinkat(in.get(), path.filename().c_str(), AT_REMOVEDIR) != 0) {
        return {errno, std::system_category()};
    }
    return {};
}

inline std::error_code set_mode(const fs::path& root, const fs::path& dir, fs::perms mode) {
    const auto opened = open_dir(root, dir);
    if (!opened.valid() || ::fchmod(opened.get(), static_cast<mode_t>(mode)) != 0) {
        return {errno, std::system_category()};
    }
    return {};
}

/// Why this account cannot take the file `path` out of its directory; no error: nothing is known
/// that would keep it. The mode of the file says nothing of that.
inline std::error_code leave_refused(const fs::path& path) {
    const auto dir = path.parent_path();
    if (::access(dir.c_str(), W_OK | X_OK) != 0) {
        const bool refused = errno == EACCES || errno == EPERM || errno == EROFS;
        return refused ? std::error_code{errno, std::system_category()} : std::error_code{};
    }

    struct stat in {};

    struct stat file {};

    // In a directory like /tmp everybody takes out their own.
    const auto self = ::geteuid();
    const bool others = self != 0 && ::stat(dir.c_str(), &in) == 0 && (in.st_mode & S_ISVTX) != 0 &&
                        in.st_uid != self && ::lstat(path.c_str(), &file) == 0 &&
                        file.st_uid != self;
    return others ? std::error_code{EPERM, std::system_category()} : std::error_code{};
}

/// Whether a call was refused because this file can have no second name here.
inline bool is_no_link(int error) {
    switch (error) {
    case EPERM:
    case EMLINK:
    case ENOSYS:
    case ENOTSUP:
#if EOPNOTSUPP != ENOTSUP
    case EOPNOTSUPP:
#endif
        return true;
    default:
        return false;
    }
}

/// Renames an entry to where nothing may be, in one step; each path is relative to the directory
/// before it. std::errc::not_supported: this system or this disk has no such step, and nothing was
/// done. A look and a plain rename would take whatever comes between the two.
inline std::error_code rename_new(int from, const char* old_name, int to, const char* new_name) {
#if defined(__linux__)
    const bool refused =
        ::syscall(SYS_renameat2, from, old_name, to, new_name, RENAME_NOREPLACE) != 0;
#elif defined(__APPLE__)
    const bool refused = ::renameatx_np(from, old_name, to, new_name, RENAME_EXCL) != 0;
#else
    const bool refused = true;
    errno = ENOSYS;
#endif
    if (!refused) {
        return {};
    }
    const bool none = errno == ENOSYS || errno == EINVAL || errno == ENOTSUP;
    return {none ? ENOTSUP : errno, std::system_category()};
}

/// Swaps the files called `name` of the staging directory `own` and of `in`, in one step.
/// std::errc::not_supported: this system or this disk has no such step, and nothing was done.
inline std::error_code swap_names(int own, int in, const char* name) {
#if defined(__linux__)
    const bool refused = ::syscall(SYS_renameat2, own, name, in, name, RENAME_EXCHANGE) != 0;
#elif defined(__APPLE__)
    const bool refused = ::renameatx_np(own, name, in, name, RENAME_SWAP) != 0;
#else
    const bool refused = true;
    errno = ENOSYS;
#endif
    if (!refused) {
        return {};
    }
    const bool none = errno == ENOSYS || errno == EINVAL || errno == ENOTSUP;
    return {none ? ENOTSUP : errno, std::system_category()};
}

/// Renames an entry in a directory that no other account can enter, to where nothing may be: a look
/// is enough where there is no such step.
inline std::error_code rename_private(int dir, const char* old_name, const char* new_name) {
    const auto refused = rename_new(dir, old_name, dir, new_name);
    if (refused != std::errc::not_supported) {
        return refused;
    }

    struct stat there {};

    if (::fstatat(dir, new_name, &there, AT_SYMLINK_NOFOLLOW) == 0) {
        return std::make_error_code(std::errc::file_exists);
    }
    return ::renameat(dir, old_name, dir, new_name) == 0
               ? std::error_code{}
               : std::error_code{errno, std::system_category()};
}

/// The same for a file that is held in a staging directory. Where the disk has no such step it gets
/// its new name by a link, and then loses the old one. Of a name that everybody sees that would
/// take away what somebody saved there in between, by a rename as editors do: never for one.
inline std::error_code move_new(int from, const char* old_name, int to, const char* new_name) {
    const auto refused = rename_new(from, old_name, to, new_name);
    if (refused != std::errc::not_supported) {
        return refused;
    }
    if (::linkat(from, old_name, to, new_name, 0) == 0) {
        ::unlinkat(from, old_name, 0); // two names of one file: the other is what counts
        return {};
    }
    if (is_no_link(errno)) { // neither: exFAT on macOS, some mounts

        struct stat there {};

        const bool taken = ::fstatat(to, new_name, &there, AT_SYMLINK_NOFOLLOW) == 0;
        errno = taken ? EEXIST : ENOTSUP;
    }
    return {errno, std::system_category()};
}

/// The same as swap_names() in steps, where the disk has no such one but can give a file a second
/// name; `target` is the file of `in`. That is taken into `own` first, whatever it is by then, and
/// so nothing is ever renamed over it. There it has its own name, and the staged one staged_name:
/// put_back_stopped() knows by the two that a call was killed while nothing had the name. Then
/// `is_expected` says whether it is the file that is to be replaced. If it is, the staged one gets
/// its name by a link, which takes nobody's; else it goes back, and that by one too.
/// Swap::drifted: it was another one, or somebody has saved there since, and what was saved last is
/// in place. Throws IoError; a file that could not go back is in `own` then, beside staged_name.
template <class Proof>
Swap swap_by_link(int own, int in, const char* name, const fs::path& target,
                  const Proof& is_expected) {
    struct stat there {};

    if (::fstatat(in, name, &there, AT_SYMLINK_NOFOLLOW) == 0 && !S_ISREG(there.st_mode)) {
        return Swap::drifted;
    }
    // It has to be able to come back, and only doing it tells: before it is taken out.
    if (::linkat(in, name, own, staged_name, 0) != 0) {
        if (is_no_link(errno)) {
            return Swap::unsupported;
        }
        cannot("replace", target, errno, space_fix);
    }
    ::unlinkat(own, staged_name, 0);
    if (::renameat(own, name, own, staged_name) != 0) {
        cannot("replace", target, errno, space_fix);
    }
    // The staged one alone is held again. A file that is there by its name then goes.
    const auto take_up = [&] { ::renameat(own, staged_name, own, name); };
    if (::renameat(in, name, own, name) != 0) {
        const int error = errno;
        take_up();
        cannot("replace", target, error, replace_fix);
    }
    const auto give_back = [&] {
        const auto failed = move_new(own, name, in, name);
        if (!failed) {
            take_up();
        }
        return failed;
    };
    bool expected = false;
    try {
        expected = is_expected();
    } catch (const core::Error&) {
        static_cast<void>(give_back()); // or it is held, as whoever catches this can see
        throw;
    }
    std::error_code refused; // the staged one
    if (expected) {
        if (::linkat(own, staged_name, in, name, 0) == 0) {
            ::unlinkat(own, staged_name, 0);
            return Swap::done;
        }
        refused.assign(errno, std::system_category());
    }
    const auto stuck = refused == std::errc::file_exists ? refused : give_back();
    if (expected && stuck == std::errc::file_exists) {
        take_up(); // a newer one has its place, and nobody misses the text that was planned on
        return Swap::drifted;
    }
    if (stuck) {
        cannot("put back", target, stuck.value(), space_fix);
    }
    if (refused) {
        cannot("replace", target, refused.value(), space_fix);
    }
    return Swap::drifted;
}

/// One of the two for paths below `root`.
inline std::error_code between(const fs::path& root, const fs::path& from, const fs::path& to,
                               std::error_code (*moved)(int, const char*, int, const char*)) {
    const auto old_dir = open_dir(root, from.parent_path());
    if (!old_dir.valid()) {
        return {errno, std::system_category()};
    }
    const auto new_dir = open_dir(root, to.parent_path());
    if (!new_dir.valid()) {
        return {errno, std::system_category()};
    }
    return moved(old_dir.get(), from.filename().c_str(), new_dir.get(), to.filename().c_str());
}

inline std::error_code rename_new(const fs::path& root, const fs::path& from, const fs::path& to) {
    return between(root, from, to, rename_new);
}

inline std::error_code move_new(const fs::path& root, const fs::path& from, const fs::path& to) {
    return between(root, from, to, move_new);
}

/// Gives the file at `from` the name `to` as well, both below `root`. Throws IoError where no other
/// way is better.
inline Link link_new(const fs::path& root, const fs::path& from, const fs::path& to) {
    const auto old_dir = enter_dir(root, from.parent_path());
    const auto new_dir = enter_dir(root, to.parent_path());
    if (::linkat(old_dir.get(), from.filename().c_str(), new_dir.get(), to.filename().c_str(), 0) ==
        0) {
        return Link::made;
    }
    if (errno == EEXIST) {
        return Link::taken;
    }
    if (errno == EXDEV) {
        return Link::across;
    }
    if (is_no_link(errno)) {
        return Link::none;
    }
    cannot("create", to, errno, space_fix);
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
