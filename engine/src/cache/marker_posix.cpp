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
    MarkerTemp(int staging, const fs::path& path) : staging_(staging), path_(path) {
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            name_ = marker_temp_name(static_cast<std::uint64_t>(::getpid()));
            file_ = core::UniqueFd(
                ::openat(staging_, name_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
            if (file_.valid()) {
                return;
            }
            if (errno != EEXIST) {
                fail("cannot create marker temporary file for", path_);
            }
        }
        fail("no available marker temporary file for", path_);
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
    int staging_;
    fs::path path_;
    std::string name_;
    core::UniqueFd file_;
};

} // namespace

void write_marker_files(const std::filesystem::path& root, std::string_view json) {
    const auto path = root / ".ulsp";
    const core::UniqueFd checkout(::open(root.c_str(), search_flags));
    if (!checkout.valid()) {
        fail("cannot open workspace root", root);
    }
    core::UniqueFd directory(::openat(checkout.get(), ".ulsp", search_flags));
    if (!directory.valid() && errno == ENOENT) {
        if (::mkdirat(checkout.get(), ".ulsp", 01777) != 0 && errno != EEXIST) {
            fail("cannot create marker directory", path);
        }
        directory = core::UniqueFd(::openat(checkout.get(), ".ulsp", search_flags));
    }
    if (!directory.valid()) {
        fail("cannot open marker directory", path);
    }
    int staging = directory.get();
    core::UniqueFd scratch;
    const auto target = directory_info(directory.get(), path);
    if (!protects_staging_names(target)) {
        const auto workspace = directory_info(checkout.get(), root);
        if (workspace.st_dev == target.st_dev && protects_staging_names(workspace)) {
            staging = checkout.get();
        } else {
            std::error_code error;
            const auto temporary = fs::temp_directory_path(error);
            if (error) {
                marker_io_error("cannot locate a staging parent for", path, error);
            }
            scratch = core::UniqueFd(::open(temporary.c_str(), search_flags));
            if (!scratch.valid()) {
                fail("cannot open marker staging parent", temporary);
            }
            const auto info = directory_info(scratch.get(), temporary);
            if (info.st_dev != target.st_dev || !protects_staging_names(info)) {
                marker_io_error("marker staging requires a parent with protected entries on "
                                "the same filesystem as",
                                path, std::make_error_code(std::errc::permission_denied));
            }
            staging = scratch.get();
        }
    }
    MarkerTemp(staging, path / ".gitignore").publish(directory.get(), ".gitignore", "*\n");
    MarkerTemp(staging, path / "index.json").publish(directory.get(), "index.json", json);
    const core::UniqueFd sync(::openat(directory.get(), ".", O_RDONLY | dir_flags));
    if (sync.valid()) {
        (void)::fsync(sync.get());
    }
}

} // namespace ulsp::cache::detail
