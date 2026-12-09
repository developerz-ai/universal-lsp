#include "cache/marker_files.hpp"
#include "cache/marker_posix.hpp"

#include <linux/fs.h>
#include <linux/limits.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <fstream>

namespace ulsp::cache::detail::marker_posix {
namespace {

namespace fs = std::filesystem;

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
    if (((root_info.st_mode & S_ISGID) != 0 && info.st_gid != root_info.st_gid) ||
        ((info.st_mode & S_ISGID) != 0 &&
         (directory_info(directory.get(), path).st_mode & S_ISGID) == 0)) {
        return {};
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

bool known_checkout_group(gid_t group) {
    // Stat can report the same overflow ID for different groups outside a
    // user namespace's mapping. Their numeric equality proves nothing.
    std::ifstream configured("/proc/sys/kernel/overflowgid");
    gid_t overflow = 65534;
    gid_t value = 0;
    if (configured >> value) {
        overflow = value;
    }
    return group != overflow;
}

bool match_checkout_group(int staging, const struct stat& root_info, const fs::path& path) {
    const auto info = directory_info(staging, path);
    const bool different_group = info.st_gid != root_info.st_gid;
    // With grpid, mkdir inherits its parent's group even without setgid.
    // Provide the kernel the same inputs as mkdir in the checkout.
    if (different_group && ::fchown(staging, static_cast<uid_t>(-1), root_info.st_gid) != 0) {
        if (errno == EPERM || errno == EACCES || errno == EINVAL) {
            return false;
        }
        fail("cannot inherit the marker checkout group in", path);
    }
    const auto group_mode = root_info.st_mode & S_ISGID;
    if ((different_group || (info.st_mode & S_ISGID) != group_mode) &&
        ::fchmod(staging, S_IRWXU | group_mode) != 0) {
        fail("cannot inherit the marker checkout directory mode in", path);
    }
    // A chmod can silently clear setgid for a group to which we do not belong.
    const auto verified = directory_info(staging, path);
    return verified.st_gid == root_info.st_gid && (verified.st_mode & S_ISGID) == group_mode;
}

void copy_checkout_acl(int checkout, int staging, const fs::path& path) {
    // Copy the checkout default ACL without widening staging access.
    constexpr const char* default_acl = "system.posix_acl_default";
    std::array<char, XATTR_SIZE_MAX> bytes{};
    const core::UniqueFd readable(::openat(checkout, ".", O_RDONLY | dir_flags));
    // Linux fgetxattr needs a real read descriptor. Retain the pinned path
    // fallback for a checkout that only grants write and search.
    const auto size = readable.valid()
                          ? ::fgetxattr(readable.get(), default_acl, bytes.data(), bytes.size())
                          : ::getxattr(descriptor_path(checkout).c_str(), default_acl, bytes.data(),
                                       bytes.size());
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

} // namespace

core::UniqueFd prepare_marker_directory(int checkout, const fs::path& root,
                                        const fs::path& index_cache, const MarkerHooks& hooks) {
    const auto checkout_info = directory_info(checkout, root);
    const auto try_prepare = [&](int parent, const fs::path& path) -> core::UniqueFd {
        const bool off_checkout = parent != checkout;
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
        if (off_checkout || (checkout_info.st_mode & S_ISGID) != 0) {
            const core::UniqueFd writable(::openat(staging.get(), ".", O_RDONLY | dir_flags));
            if (!writable.valid()) {
                fail("cannot open prepared marker parent", stage_path);
            }
            if (!match_checkout_group(writable.get(), checkout_info, stage_path)) {
                return {};
            }
            if (off_checkout) {
                copy_checkout_acl(checkout, writable.get(), stage_path);
            }
        }
        return publish_marker_directory(checkout, staging.get(), checkout_info, root, hooks);
    };
    if (auto directory = try_prepare(checkout, root); directory.valid()) {
        return directory;
    }
    if (!known_checkout_group(checkout_info.st_gid)) {
        marker_io_error("cannot verify the checkout group for marker preparation at", root,
                        std::make_error_code(std::errc::permission_denied));
    }
    if (!index_cache.empty()) {
        const core::UniqueFd cache(::open(index_cache.c_str(), search_flags));
        if (auto directory = try_prepare(cache.get(), index_cache); directory.valid()) {
            return directory;
        }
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

} // namespace ulsp::cache::detail::marker_posix
