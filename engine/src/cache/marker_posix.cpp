#include "cache/marker_files.hpp"
#include "engine/core/handles.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>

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

bool protects_staging_names(const struct stat& info) {
    // The owner can always change entries. Other users cannot remove a file
    // we own in a sticky directory, or write a private parent's entries.
    return (info.st_uid == ::geteuid() || info.st_uid == 0) &&
           ((info.st_mode & (S_IWGRP | S_IWOTH)) == 0 || (info.st_mode & S_ISVTX) != 0);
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

    void publish(int directory, const char* name, std::string_view data) {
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
        if (::renameat(staging_, name_.c_str(), directory, name) != 0) {
            fail("cannot publish", path_);
        }
        name_.clear();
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
    core::UniqueFd scratch;
    MarkerTemp temporary(path, hooks);
    int staging = -1;
    fs::path staging_path;
    const auto try_stage = [&](int fd, const fs::path& candidate) {
        if (fd < 0) {
            return false;
        }
        const auto info = directory_info(fd, candidate);
        if (info.st_dev != target.st_dev || !protects_staging_names(info) ||
            !temporary.create(fd, candidate)) {
            return false;
        }
        staging = fd;
        staging_path = candidate;
        return true;
    };
    if (!try_stage(directory.get(), path) && !try_stage(checkout.get(), root)) {
        std::error_code error;
        const auto system_temp = fs::temp_directory_path(error);
        if (!error) {
            scratch = core::UniqueFd(::open(system_temp.c_str(), search_flags));
            (void)try_stage(scratch.get(), system_temp);
        }
        if (staging < 0) {
            // Keep this directory entry. In a shared parent deletion cannot
            // be conditioned on the entry still naming the directory we opened.
            const std::string folder = ".marker-staging." + std::to_string(::geteuid());
            const auto private_path = path / folder;
            if (::mkdirat(directory.get(), folder.c_str(), 0700) != 0 && errno != EEXIST) {
                fail("cannot create private marker staging directory", private_path);
            }
            scratch = core::UniqueFd(::openat(directory.get(), folder.c_str(), search_flags));
            if (!scratch.valid()) {
                fail("cannot open private marker staging directory", private_path);
            }
            const auto info = directory_info(scratch.get(), private_path);
            if (info.st_uid != ::geteuid() || (info.st_mode & 0777) != 0700) {
                marker_io_error("marker staging requires an owned 0700 directory at", private_path,
                                std::make_error_code(std::errc::permission_denied));
            }
            if (!try_stage(scratch.get(), private_path)) {
                marker_io_error("cannot stage marker on the destination filesystem at",
                                private_path, std::make_error_code(std::errc::permission_denied));
            }
        }
    }
    temporary.publish(directory.get(), ".gitignore", "*\n");
    if (!temporary.create(staging, staging_path)) {
        fail("cannot create marker temporary file in", staging_path);
    }
    temporary.publish(directory.get(), "index.json", json);
    const core::UniqueFd sync(::openat(directory.get(), ".", O_RDONLY | dir_flags));
    if (sync.valid()) {
        (void)::fsync(sync.get());
    }
}

} // namespace ulsp::cache::detail
