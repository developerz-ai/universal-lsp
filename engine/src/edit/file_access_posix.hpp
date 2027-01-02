// The owner, mode and access control list of an open file, as one value: read
// from one file, given to another, compared. Never by name, so it cannot reach
// a file that took the name meanwhile. POSIX only, private to engine/src/edit.
#ifndef ULSP_ENGINE_SRC_EDIT_FILE_ACCESS_POSIX_HPP
#define ULSP_ENGINE_SRC_EDIT_FILE_ACCESS_POSIX_HPP

#if !defined(_WIN32)
#include "engine/core/beneath.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/path_encoding.hpp"
#include "file_names_posix.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#if defined(__linux__)
#include <sys/xattr.h>
#elif defined(__APPLE__)
#include "core/private_dir_acl_mac.hpp"

#include <sys/xattr.h>
#endif

namespace ulsp::edit::detail {

inline bool replaceable(int fd) {
    struct stat st {};

    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        return false;
    }
#if defined(__linux__) || defined(__APPLE__)
    const auto list = [fd](char* out, std::size_t size) {
#if defined(__APPLE__)
        return ::flistxattr(fd, out, size, 0);
#else
        return ::flistxattr(fd, out, size);
#endif
    };
    const auto needed = list(nullptr, 0);
    if (needed <= 0) {
        return needed == 0 || errno == ENOTSUP || errno == EOPNOTSUPP;
    }
    constexpr char acl[] = "system.posix_acl_access";
    char only_acl[sizeof(acl)]{};
    constexpr auto acl_size = static_cast<decltype(list(nullptr, 0))>(sizeof(acl));
    return needed == acl_size && list(only_acl, sizeof(only_acl)) == needed &&
           std::string_view(only_acl, sizeof(only_acl)) == std::string_view(acl, sizeof(acl));
#else
    return false;
#endif
}

inline core::UniqueFd open_entry_at(int dir, const fs::path& name) {
    constexpr int flags = O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC;
    return core::UniqueFd(::openat(dir, name.c_str(), flags));
}

inline bool replaceable(const fs::path& path) {
    return replaceable(open_entry_at(AT_FDCWD, path).get());
}

inline core::UniqueFd open_move_entry(const fs::path& root, const fs::path& path) {
    const auto parent = open_dir(root, path.parent_path());
    return parent.valid() ? open_entry_at(parent.get(), path.filename()) : core::UniqueFd{};
}

inline void require_replaceable(const fs::path& root, const fs::path& path) {
    if (!replaceable(open_move_entry(root, path).get())) {
        throw core::IoError("edit::move_files",
                            core::path_to_utf8(path) +
                                " has another link or metadata that cannot be preserved",
                            "move it without changing its bytes or edit it by hand");
    }
}

inline std::optional<Held> eligible_entry(int fd) {
    struct stat info {};

    if (!replaceable(fd) || ::fstat(fd, &info) != 0 || info.st_nlink != 1) {
        return std::nullopt;
    }
    return held_of(info);
}

/// A mount point cannot be renamed over: a container mounts single files.
inline void require_movable(const fs::path& target) {
#if defined(__linux__)
    constexpr std::uint64_t mount_root = 0x2000; // STATX_ATTR_MOUNT_ROOT

    struct statx info {};

    if (::statx(AT_FDCWD, target.c_str(), AT_SYMLINK_NOFOLLOW, 0, &info) == 0 &&
        (info.stx_attributes & info.stx_attributes_mask & mount_root) != 0) {
        cannot("replace", target, EBUSY, "it is a mount point: edit the file it mounts");
    }
#else
    static_cast<void>(target);
#endif
}

inline bool entry_has_text(int fd, std::string_view text) {
    std::array<char, std::size_t{64} * 1024> chunk{};
    for (;;) {
        const auto n = ::read(fd, chunk.data(), chunk.size());
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return n == 0 && text.empty();
        }
        const std::string_view got(chunk.data(), static_cast<std::size_t>(n));
        if (!text.starts_with(got)) {
            return false;
        }
        text.remove_prefix(got.size());
    }
}

struct FileAccess {
    uid_t owner = 0;
    gid_t group = 0;
    mode_t mode = 0; // the kind of file included
    std::string acl; // the system's own bytes, "" without one

    bool operator==(const FileAccess&) const = default;

    /// nullopt, with errno set, when it cannot be read.
    static std::optional<FileAccess> read(int file) {
        struct stat info {};

        if (::fstat(file, &info) != 0) {
            return std::nullopt;
        }
        FileAccess access{info.st_uid, info.st_gid, info.st_mode, {}};
        return read_acl(file, access.acl) ? std::optional(std::move(access)) : std::nullopt;
    }

    /// Makes `file`, which this process owns, exactly this. False, with errno
    /// set, when it cannot: also when the system took less than it was given, as
    /// chmod drops the set-group-id bit of a group the caller is not in.
    bool give(int file) const {
        struct stat now {};

        // The list before the mode: the group bits of a file with a POSIX ACL are
        // its mask, and alone would give the group what the list does not. The
        // mode last: a new owner takes the set-id bits away.
        const bool given =
            ::fstat(file, &now) == 0 &&
            ((now.st_uid == owner && now.st_gid == group) || ::fchown(file, owner, group) == 0) &&
            give_acl(file, acl) && ::fchmod(file, mode & 07777U) == 0;
        const int error = given ? EPERM : errno;
        if (given && read(file) == *this) {
            return true;
        }
        errno = error;
        return false;
    }

    /// Takes the list away that a new file got from its directory.
    static bool clear_acl(int file) { return give_acl(file, {}); }

    /// Gives the directory `to` the list that what is made in the directory `from` gets, or none.
    /// It is one of its own on Linux; on macOS the entries of the one list say it.
    static bool give_default_acl(int from, int to) {
#if defined(__linux__)
        std::string acl;
        return read_acl(from, acl, default_list) && give_acl(to, acl, default_list);
#else
        static_cast<void>(from);
        static_cast<void>(to);
        return true;
#endif
    }

private:
#if defined(__linux__)
    static constexpr const char* access_list = "system.posix_acl_access";
    static constexpr const char* default_list = "system.posix_acl_default";

    static bool read_acl(int file, std::string& acl, const char* name = access_list) {
        const auto size = ::fgetxattr(file, name, nullptr, 0);
        if (size < 0) {
            return errno == ENODATA || errno == ENOTSUP;
        }
        acl.resize(static_cast<std::size_t>(size));
        // One that grows between the two calls fails with ERANGE.
        const auto got = ::fgetxattr(file, name, acl.data(), acl.size());
        acl.resize(got < 0 ? 0 : static_cast<std::size_t>(got));
        return got >= 0;
    }

    static bool give_acl(int file, const std::string& acl, const char* name = access_list) {
        if (acl.empty()) {
            return ::fremovexattr(file, name) == 0 || errno == ENODATA || errno == ENOTSUP;
        }
        return ::fsetxattr(file, name, acl.data(), acl.size(), 0) == 0;
    }
#elif defined(__APPLE__)
    static bool read_acl(int file, std::string& acl) {
        const core::detail::Acl held(::acl_get_fd_np(file, ACL_TYPE_EXTENDED));
        if (!held) {
            return errno == ENOENT || errno == ENOTSUP;
        }
        const auto size = ::acl_size(held.get());
        if (size <= 0) {
            return false;
        }
        acl.resize(static_cast<std::size_t>(size));
        return ::acl_copy_ext(acl.data(), held.get(), size) == size;
    }

    static bool give_acl(int file, const std::string& acl) {
        const core::detail::Acl given(acl.empty() ? ::acl_init(1) : ::acl_copy_int(acl.data()));
        return given && (::acl_set_fd_np(file, given.get(), ACL_TYPE_EXTENDED) == 0 ||
                         (acl.empty() && errno == ENOTSUP));
    }
#else
    static bool read_acl(int, std::string&) { return true; }

    static bool give_acl(int, const std::string&) { return true; }
#endif
};

/// Whether the file `file` has the owner, the group, the mode and the list of `other`, as a copy
/// that is made of it has them all.
inline bool has_access_of(const fs::path& file, const fs::path& other) {
    const auto access = [](const fs::path& path) {
        const core::UniqueFd opened(
            ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
        return opened.valid() ? FileAccess::read(opened.get()) : std::nullopt;
    };
    const auto one = access(file);
    return one && one == access(other);
}

/// Lets into the new directory `to` whom the old one, `from`, lets in, and its owner for all: its
/// owner, its group, its lists and its mode. What a directory has from the one it is made in would
/// let in others: the group, where that one has the set-group-id bit and on macOS always, and a
/// default list, which is also what each file gets that is made in it later. So is the group, by
/// the set-group-id bit. An error: this account cannot, and somebody would get more than before, or
/// its owner less.
inline std::error_code give_access(const fs::path& root, const fs::path& from, const fs::path& to) {
    const auto old_dir = open_dir(root, from);
    const auto new_dir = old_dir.valid() ? open_dir(root, to) : core::UniqueFd();
    auto access = new_dir.valid() ? FileAccess::read(old_dir.get()) : std::nullopt;
    const auto made = access ? FileAccess::read(new_dir.get()) : std::nullopt;
    if (!access || !made || !FileAccess::give_default_acl(old_dir.get(), new_dir.get())) {
        return {errno, std::system_category()};
    }
    const auto others = access->mode & S_IRWXO;
    const bool as_others = access->acl.empty() && (access->mode & S_IRWXG) >> 3U == others;
#if defined(__APPLE__)
    constexpr bool hands_on_its_group = false; // each does there, with the bit and without
#else
    const bool hands_on_its_group = (access->mode & S_ISGID) != 0;
#endif
    const bool group_as_others = as_others && !hands_on_its_group;
    // Where everybody takes out only their own, as in /tmp, its owner may take out all.
    const bool owner_as_others =
        as_others && (access->mode & S_ISVTX) == 0 && (access->mode & S_IRWXU) >> 6U == others;
    access->mode = static_cast<mode_t>(access->mode | S_IRWXU);
    // To be the one or the other, or in one of the two groups, says nothing then.
    if (owner_as_others && ::fchown(new_dir.get(), access->owner, access->group) != 0) {
        access->owner = made->owner;
    }
    if (group_as_others && ::fchown(new_dir.get(), access->owner, access->group) != 0) {
        access->group = made->group;
    }
    if (access->give(new_dir.get())) {
        return {};
    }
#if defined(__APPLE__)
    // The system leaves the set-group-id bit out for who is not in the group. It says nothing
    // there.
    access->mode = static_cast<mode_t>(access->mode & ~static_cast<mode_t>(S_ISGID));
    if (access->give(new_dir.get())) {
        return {};
    }
#endif
    return {errno, std::system_category()};
}

} // namespace ulsp::edit::detail

#endif // !defined(_WIN32)

#endif // ULSP_ENGINE_SRC_EDIT_FILE_ACCESS_POSIX_HPP
