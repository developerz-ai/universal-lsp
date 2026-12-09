#include "cache/marker_files.hpp"
#include "engine/core/handles.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>

#if defined(__APPLE__)
#include <sys/acl.h>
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

bool has_plain_permissions(int directory) {
#if defined(__APPLE__)
    // Darwin extended ACLs can grant entry changes independently of mode bits,
    // and inherited ACLs can grant access to a newly created temporary file.
    acl_t acl = ::acl_get_fd_np(directory, ACL_TYPE_EXTENDED);
    if (acl == nullptr) {
        return errno == ENOENT; // Darwin reports an absent ACL as ENOENT.
    }
    ::acl_free(acl);
    return false;
#else
    (void)directory;
    return true;
#endif
}

bool protects_staging_names(int directory, const struct stat& info) {
    // Other users cannot remove our entry in a sticky directory or write a
    // private parent's entries when access is governed by the mode bits.
    return (info.st_uid == ::geteuid() || info.st_uid == 0) &&
           ((info.st_mode & (S_IWGRP | S_IWOTH)) == 0 || (info.st_mode & S_ISVTX) != 0) &&
           has_plain_permissions(directory);
}

core::UniqueFd open_private_staging(int directory, const std::string& folder,
                                    const fs::path& private_path) {
    // Keep this directory entry. In a shared parent deletion cannot be
    // conditioned on the entry still naming the directory we opened.
    if (::mkdirat(directory, folder.c_str(), 0700) != 0 && errno != EEXIST) {
        fail("cannot create private marker staging directory", private_path);
    }
    // Use a descriptor that permits chmod. A creation umask of 0177 strips
    // search permission, but still allows the owner to open and inspect it.
    core::UniqueFd scratch(::openat(directory, folder.c_str(), O_RDONLY | dir_flags));
    if (!scratch.valid()) {
        fail("cannot open private marker staging directory", private_path);
    }
    const auto info = directory_info(scratch.get(), private_path);
    if (info.st_uid != ::geteuid() || (info.st_mode & 0077) != 0 ||
        !has_plain_permissions(scratch.get())) {
        marker_io_error("marker staging requires an owner-only directory at", private_path,
                        std::make_error_code(std::errc::permission_denied));
    }
    if ((info.st_mode & 0777) != 0700 && ::fchmod(scratch.get(), 0700) != 0) {
        fail("cannot make private marker staging directory searchable", private_path);
    }
    return scratch;
}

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

    bool publish(int directory, const char* name, std::string_view data, const fs::path& parent) {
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
        std::error_code error;
        if (hooks_.before_rename) {
            error = hooks_.before_rename(parent / name_);
        }
        if (!error && ::renameat(staging_, name_.c_str(), directory, name) != 0) {
            error = {errno, std::generic_category()};
        }
        if (error == std::errc::cross_device_link) {
            return false; // Same st_dev can still cross a mount boundary.
        }
        if (error) {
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
    if (!directory.valid() && errno == ENOENT) {
        if (::mkdirat(checkout.get(), ".ulsp", 0777) != 0 && errno != EEXIST) {
            fail("cannot create marker directory", path);
        }
        directory = core::UniqueFd(::openat(checkout.get(), ".ulsp", search_flags));
    }
    if (!directory.valid()) {
        fail("cannot open marker directory", path);
    }
    const auto target = directory_info(directory.get(), path);
    const auto try_file = [&](int fd, const fs::path& parent, const char* name,
                              std::string_view contents) {
        MarkerTemp temporary(path, hooks);
        return temporary.create(fd, parent) &&
               temporary.publish(directory.get(), name, contents, parent);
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
            ignore_published = try_file(fd, candidate, ".gitignore", "*\n");
        }
        return ignore_published && try_file(fd, candidate, "index.json", json);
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
