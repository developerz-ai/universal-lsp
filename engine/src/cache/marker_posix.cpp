#include "cache/marker_files.hpp"
#include "engine/core/handles.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cerrno>

#if defined(__linux__)
#include <linux/fs.h>
#include <linux/limits.h>
#include <linux/magic.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#elif defined(__APPLE__)
#include <membership.h>
#include <sys/acl.h>
#include <sys/mount.h>
#include <uuid/uuid.h>
#endif

namespace ulsp::cache::detail {
namespace {

namespace fs = std::filesystem;
constexpr int dir_flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#if defined(O_PATH)
constexpr int search_flags = O_PATH | dir_flags;
#elif defined(O_SEARCH)
constexpr int search_flags = O_SEARCH | dir_flags;
#else
constexpr int search_flags = O_RDONLY | dir_flags;
#endif

[[noreturn]] void fail(std::string_view action, const fs::path& path) {
    marker_io_error(action, path, {errno, std::generic_category()});
}

struct stat directory_info(int directory, const fs::path& path) {
    struct stat info {};

    if (::fstat(directory, &info) != 0) {
        fail("cannot inspect marker staging parent", path);
    }
    return info;
}

bool owner_only_acl(int directory, uid_t owner) {
#if defined(__linux__)
    (void)owner;

    // These local filesystems enforce POSIX modes and ACL masks in the
    // kernel. Remote servers and user-space filesystems may apply other ACLs.
    struct statfs filesystem {};

    if (::fstatfs(directory, &filesystem) != 0) {
        return false;
    }
    switch (filesystem.f_type) {
    case EXT4_SUPER_MAGIC:
    case BTRFS_SUPER_MAGIC:
    case F2FS_SUPER_MAGIC:
    case OVERLAYFS_SUPER_MAGIC:
    case RAMFS_MAGIC:
    case TMPFS_MAGIC:
    case XFS_SUPER_MAGIC:
        return true;
    default:
        return false;
    }
#elif defined(__APPLE__)
    struct statfs filesystem {};

    if (::fstatfs(directory, &filesystem) != 0 || (filesystem.f_flags & MNT_LOCAL) == 0 ||
        (filesystem.f_flags & MNT_UNKNOWNPERMISSIONS) != 0) {
        return false;
    }
    // Include inherit-only entries: they may apply to our staging file.
    const auto acl = ::acl_get_fd_np(directory, ACL_TYPE_EXTENDED);
    if (acl == nullptr) {
        return errno == ENOENT; // Darwin reports an absent ACL as ENOENT.
    }
    const core::Handle<void, ::acl_free> held(acl);
    uuid_t owner_id{};
    if (::acl_valid(acl) != 0 || ::mbr_uid_to_uuid(owner, owner_id) != 0) {
        return false;
    }
    acl_entry_t entry{};
    for (int next = ACL_FIRST_ENTRY; ::acl_get_entry(acl, next, &entry) == 0;
         next = ACL_NEXT_ENTRY) {
        acl_tag_t tag{};
        if (::acl_get_tag_type(entry, &tag) != 0) {
            return false;
        }
        if (tag == ACL_EXTENDED_DENY) {
            continue; // Denies cannot grant another account access.
        }
        const core::Handle<void, ::acl_free> principal(::acl_get_qualifier(entry));
        if (tag != ACL_EXTENDED_ALLOW || !principal ||
            ::uuid_compare(static_cast<const unsigned char*>(principal.get()), owner_id) != 0) {
            return false;
        }
    }
    return errno == EINVAL; // End of a validated Darwin ACL.
#else
    // A POSIX mode alone does not rule out independent ACLs on other Unix
    // platforms (for example, NFSv4 ACLs on FreeBSD ZFS).
    (void)directory;
    (void)owner;
    return false;
#endif
}

#if defined(__linux__)
std::string descriptor_path(int directory) {
    return "/proc/self/fd/" + std::to_string(directory);
}
#endif

int chmod_directory(int directory, mode_t mode) {
#if defined(__linux__) && defined(O_PATH)
#if defined(SYS_fchmodat2)
    const auto result = ::syscall(SYS_fchmodat2, directory, "", mode, AT_EMPTY_PATH);
    if (result == 0 || (errno != ENOSYS && errno != EINVAL)) {
        return static_cast<int>(result);
    }
#endif
    // Older Linux kernels can chmod the same pinned inode through procfs.
    const auto pinned = descriptor_path(directory);
    return ::chmod(pinned.c_str(), mode);
#else
    return ::fchmod(directory, mode);
#endif
}

bool protects_staging_names(int directory, const struct stat& info) {
    // Other users cannot remove our entry in a sticky directory or write a
    // private parent's entries when access is governed by the mode bits.
    return (info.st_uid == ::geteuid() || info.st_uid == 0) &&
           ((info.st_mode & (S_IWGRP | S_IWOTH)) == 0 || (info.st_mode & S_ISVTX) != 0) &&
           owner_only_acl(directory, info.st_uid);
}

core::UniqueFd pin_private_staging(int directory, const std::string& folder, const fs::path& path) {
    // Linux needs only a path handle here: the umask may strip owner read
    // or search permission. Verify the pinned directory before adjusting it.
    core::UniqueFd scratch(::openat(directory, folder.c_str(), search_flags));
    if (!scratch.valid()) {
        fail("cannot open private marker staging directory", path);
    }
    const auto info = directory_info(scratch.get(), path);
    if (info.st_uid != ::geteuid() || (info.st_mode & 0077) != 0 ||
        !owner_only_acl(scratch.get(), info.st_uid)) {
        marker_io_error("marker staging requires an owner-only directory at", path,
                        std::make_error_code(std::errc::permission_denied));
    }
    if ((info.st_mode & 0777) != 0700 &&
        chmod_directory(scratch.get(), (info.st_mode & S_ISGID) | S_IRWXU) != 0) {
        fail("cannot make private marker staging directory searchable", path);
    }
    return scratch;
}

core::UniqueFd open_private_staging(int directory, const std::string& folder,
                                    const fs::path& path) {
    // Keep this entry. In a shared parent deletion cannot be conditioned on
    // the entry still naming the directory we opened.
    if (::mkdirat(directory, folder.c_str(), 0700) != 0 && errno != EEXIST) {
        fail("cannot create private marker staging directory", path);
    }
    return pin_private_staging(directory, folder, path);
}

#if defined(__linux__)
class PreparedDirectory {
public:
    PreparedDirectory(int parent, const fs::path& path, mode_t mode) : parent_(parent) {
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            name = ".ulsp-prepare." + marker_temp_name(path, {});
            if (::mkdirat(parent_, name.c_str(), mode) == 0) {
                return;
            }
            if (errno == EACCES || errno == EPERM || errno == EROFS) {
                name.clear();
                return;
            }
            if (errno != EEXIST) {
                fail("cannot create marker preparation directory in", path);
            }
        }
        marker_io_error("no available marker preparation directory in", path,
                        std::make_error_code(std::errc::file_exists));
    }

    ~PreparedDirectory() {
        if (!name.empty()) {
            (void)::unlinkat(parent_, name.c_str(), AT_REMOVEDIR);
        }
    }

    PreparedDirectory(const PreparedDirectory&) = delete;
    PreparedDirectory& operator=(const PreparedDirectory&) = delete;

    std::string name;

private:
    int parent_;
};

core::UniqueFd publish_marker_directory(int checkout, int staging, const struct stat& root_info,
                                        const fs::path& root, const MarkerHooks& hooks) {
    const auto path = root / ".ulsp";
    PreparedDirectory prepared(staging, path, 0777);
    if (prepared.name.empty()) {
        return {};
    }
    core::UniqueFd directory(::openat(staging, prepared.name.c_str(), search_flags));
    if (!directory.valid()) {
        fail("cannot open prepared marker directory for", path);
    }
    if (hooks.preparing_directory) {
        hooks.preparing_directory();
    }
    const auto info = directory_info(directory.get(), path);
    if ((info.st_mode & S_IRWXU) != S_IRWXU &&
        chmod_directory(directory.get(), (info.st_mode & 07777) | S_IRWXU) != 0) {
        fail("cannot make prepared marker directory searchable", path);
    }
    if ((root_info.st_mode & S_ISGID) != 0 &&
        (info.st_gid != root_info.st_gid ||
         (directory_info(directory.get(), path).st_mode & S_ISGID) == 0)) {
        marker_io_error("cannot retain the marker checkout setgid ownership in", path,
                        std::make_error_code(std::errc::permission_denied));
    }
    if (::syscall(SYS_renameat2, staging, prepared.name.c_str(), checkout, ".ulsp",
                  RENAME_NOREPLACE) == 0) {
        prepared.name.clear();
        return directory;
    }
    if (errno == EXDEV) {
        return {}; // Same st_dev can still cross a mount boundary.
    }
    if (errno != EEXIST) {
        fail("cannot publish marker directory", path);
    }
    directory = core::UniqueFd(::openat(checkout, ".ulsp", search_flags));
    if (!directory.valid()) {
        fail("cannot open existing marker directory", path);
    }
    return directory;
}

void copy_checkout_policy(int checkout, int staging, const struct stat& root_info,
                          const fs::path& path) {
    const auto info = directory_info(staging, path);
    const auto source = descriptor_path(checkout);
    const auto group_mode = root_info.st_mode & S_ISGID;
    if (group_mode != 0 && info.st_gid != root_info.st_gid &&
        ::fchown(staging, static_cast<uid_t>(-1), root_info.st_gid) != 0) {
        fail("cannot inherit the marker checkout group in", path);
    }
    if (((info.st_mode & S_ISGID) != group_mode ||
         (group_mode != 0 && info.st_gid != root_info.st_gid)) &&
        ::fchmod(staging, S_IRWXU | group_mode) != 0) {
        fail("cannot inherit the marker checkout directory mode in", path);
    }

    // Copy the checkout default ACL without widening staging access.
    constexpr const char* default_acl = "system.posix_acl_default";
    std::array<char, XATTR_SIZE_MAX> bytes{};
    const auto size = ::getxattr(source.c_str(), default_acl, bytes.data(), bytes.size());
    if (size >= 0) {
        if (::fsetxattr(staging, default_acl, bytes.data(), static_cast<std::size_t>(size), 0) !=
            0) {
            fail("cannot copy the marker checkout default ACL to", path);
        }
    } else if (errno == ENODATA) {
        if (::fremovexattr(staging, default_acl) != 0 && errno != ENODATA) {
            fail("cannot clear a stale marker preparation default ACL in", path);
        }
    } else if (errno != ENOTSUP) {
        fail("cannot read the marker checkout default ACL for", path);
    }
}

core::UniqueFd prepare_marker_directory(int checkout, const fs::path& root,
                                        const MarkerHooks& hooks) {
    const auto checkout_info = directory_info(checkout, root);
    const auto try_prepare = [&](int parent, const fs::path& path) -> core::UniqueFd {
        if (parent < 0) {
            return {};
        }
        const auto info = directory_info(parent, path);
        if (info.st_dev != checkout_info.st_dev || !protects_staging_names(parent, info)) {
            return {};
        }
        const PreparedDirectory temporary(parent, path, 0700);
        if (temporary.name.empty()) {
            return {};
        }
        const auto stage_path = path / temporary.name;
        const auto staging = pin_private_staging(parent, temporary.name, stage_path);
        if (parent != checkout) {
            const core::UniqueFd writable(::openat(staging.get(), ".", O_RDONLY | dir_flags));
            if (!writable.valid()) {
                fail("cannot open prepared marker parent", stage_path);
            }
            copy_checkout_policy(checkout, writable.get(), checkout_info, stage_path);
        }
        return publish_marker_directory(checkout, staging.get(), checkout_info, root, hooks);
    };
    if (auto directory = try_prepare(checkout, root); directory.valid()) {
        return directory;
    }
    const core::UniqueFd parent(::openat(checkout, "..", search_flags));
    if (auto directory = try_prepare(parent.get(), root.parent_path()); directory.valid()) {
        return directory;
    }
    std::error_code error;
    const auto temp = fs::temp_directory_path(error);
    const core::UniqueFd scratch(error ? -1 : ::open(temp.c_str(), search_flags));
    if (auto directory = try_prepare(scratch.get(), temp); directory.valid()) {
        return directory;
    }
    marker_io_error("cannot safely prepare a marker directory on the checkout filesystem at", root,
                    std::make_error_code(std::errc::permission_denied));
}
#endif

class MarkerTemp {
public:
    MarkerTemp(const fs::path& path, const MarkerHooks& hooks) : path_(path), hooks_(hooks) {}

    /// A protected parent may still deny writes. Try an exclusive create so
    /// ACLs and search permission are checked by the same operation we need.
    bool create(int staging, const fs::path& parent) {
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            auto name = marker_temp_name(path_, hooks_);
            const int fd =
                ::openat(staging, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (fd >= 0) {
                file_ = core::UniqueFd(fd);
                staging_ = staging;
                name_ = std::move(name);
                if (hooks_.staged) {
                    hooks_.staged(parent / name_);
                }
                return true;
            }
            if (errno == EACCES || errno == EPERM || errno == EROFS) {
                return false;
            }
            if (errno != EEXIST) {
                fail("cannot create marker temporary file in", parent);
            }
        }
        marker_io_error("no available marker temporary file in", parent,
                        std::make_error_code(std::errc::file_exists));
    }

    ~MarkerTemp() {
        if (!name_.empty()) {
            (void)::unlinkat(staging_, name_.c_str(), 0);
        }
    }

    MarkerTemp(const MarkerTemp&) = delete;
    MarkerTemp& operator=(const MarkerTemp&) = delete;
    MarkerTemp(MarkerTemp&&) = delete;
    MarkerTemp& operator=(MarkerTemp&&) = delete;

    bool publish(int directory, const char* name, std::string_view data, mode_t mode) {
        if (::fchmod(file_.get(), mode) != 0) {
            fail("cannot set marker permissions in", path_);
        }
        while (!data.empty()) {
            const ssize_t n = ::write(file_.get(), data.data(), data.size());
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                fail("cannot write", path_);
            }
            if (n == 0) {
                marker_io_error("cannot write", path_, std::make_error_code(std::errc::io_error));
            }
            data.remove_prefix(static_cast<std::size_t>(n));
        }
        if (::fsync(file_.get()) != 0) {
            fail("cannot sync", path_);
        }
        const int renamed = hooks_.rename ? hooks_.rename(staging_, name_.c_str(), directory, name)
                                          : ::renameat(staging_, name_.c_str(), directory, name);
        if (renamed != 0) {
            const std::error_code error(errno, std::generic_category());
            if (error == std::errc::cross_device_link) {
                return false; // Same st_dev can still cross a mount boundary.
            }
            marker_io_error("cannot publish", path_ / name, error);
        }
        name_.clear();
        return true;
    }

private:
    int staging_ = -1;
    const fs::path& path_;
    const MarkerHooks& hooks_;
    std::string name_;
    core::UniqueFd file_;
};

} // namespace

void write_marker_files(const fs::path& root, std::string_view json, const MarkerHooks& hooks) {
    const auto path = root / ".ulsp";
    const core::UniqueFd checkout(::open(root.c_str(), search_flags));
    if (!checkout.valid()) {
        fail("cannot open workspace root", root);
    }
    core::UniqueFd directory(::openat(checkout.get(), ".ulsp", search_flags));
#if defined(__linux__)
    if (!directory.valid() && errno == ENOENT) {
        directory = prepare_marker_directory(checkout.get(), root, hooks);
    }
#else
    bool created = false;
    if (!directory.valid() && errno == ENOENT) {
        created = ::mkdirat(checkout.get(), ".ulsp", 0777) == 0;
        if (!created && errno != EEXIST) {
            fail("cannot create marker directory", path);
        }
        directory = core::UniqueFd(::openat(checkout.get(), ".ulsp", search_flags));
    }
#endif
    if (!directory.valid()) {
        fail("cannot open marker directory", path);
    }
    const auto target = directory_info(directory.get(), path);
#if !defined(__linux__)
    if (created && (target.st_mode & S_IRWXU) != S_IRWXU) {
        if (target.st_uid != ::geteuid()) {
            marker_io_error("cannot verify owner of newly created marker directory at", path,
                            std::make_error_code(std::errc::permission_denied));
        }
        const auto mode = static_cast<mode_t>((target.st_mode & 07777) | S_IRWXU);
        if (chmod_directory(directory.get(), mode) != 0) {
            fail("cannot make new marker directory searchable", path);
        }
    }
#endif
    const auto try_file = [&](int fd, const fs::path& parent, const char* name,
                              std::string_view contents, mode_t mode) {
        MarkerTemp temporary(path, hooks);
        return temporary.create(fd, parent) &&
               temporary.publish(directory.get(), name, contents, mode);
    };
    bool ignore_published = false;
    const auto try_stage = [&](int fd, const fs::path& candidate) {
        if (fd < 0) {
            return false;
        }
        const auto info = directory_info(fd, candidate);
        if (info.st_dev != target.st_dev || !protects_staging_names(fd, info)) {
            return false;
        }
        if (!ignore_published) {
            ignore_published = try_file(fd, candidate, ".gitignore", "*\n", 0644);
        }
        return ignore_published && try_file(fd, candidate, "index.json", json, 0600);
    };
    bool published = try_stage(directory.get(), path) || try_stage(checkout.get(), root);
    if (!published) {
        std::error_code error;
        const auto system_temp = fs::temp_directory_path(error);
        if (!error) {
            const core::UniqueFd scratch(::open(system_temp.c_str(), search_flags));
            published = try_stage(scratch.get(), system_temp);
        }
    }
    if (!published) {
        const std::string folder = ".marker-staging." + std::to_string(::geteuid());
        const auto private_path = path / folder;
        const auto scratch = open_private_staging(directory.get(), folder, private_path);
        if (!try_stage(scratch.get(), private_path)) {
            marker_io_error("cannot stage marker on the destination filesystem at", private_path,
                            std::make_error_code(std::errc::permission_denied));
        }
    }
    const core::UniqueFd sync(::openat(directory.get(), ".", O_RDONLY | dir_flags));
    if (sync.valid()) {
        (void)::fsync(sync.get());
    }
}

} // namespace ulsp::cache::detail
