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

class MarkerTemp {
public:
    MarkerTemp(int directory, const fs::path& path) : directory_(directory), path_(path) {
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            name_ = marker_temp_name(static_cast<std::uint64_t>(::getpid()));
            if (::mkdirat(directory_, name_.c_str(), 0700) == 0) {
                stage_ = core::UniqueFd(::openat(directory_, name_.c_str(), O_RDONLY | dir_flags));
                if (!stage_.valid()) {
                    fail("cannot open marker staging directory for", path_);
                }

                struct stat info {};

                if (::fstat(stage_.get(), &info) != 0) {
                    fail("cannot inspect marker staging directory for", path_);
                }
                if (info.st_uid != ::geteuid() || (info.st_mode & 0077) != 0) {
                    marker_io_error("marker staging directory is not private at", path_,
                                    std::make_error_code(std::errc::permission_denied));
                }
                // The user's umask may remove search permission. Restore
                // owner access on the verified private directory handle.
                if ((info.st_mode & 0700) != 0700 && ::fchmod(stage_.get(), 0700) != 0) {
                    fail("cannot enable owner access on marker staging directory for", path_);
                }
                return;
            }
            if (errno != EEXIST) {
                fail("cannot create marker staging directory for", path_);
            }
        }
        fail("no available marker staging directory for", path_);
    }

    ~MarkerTemp() {
        if (file_.valid()) {
            (void)::unlinkat(stage_.get(), payload, 0);
        }

        struct stat staged {};

        struct stat named {};

        if (::fstat(stage_.get(), &staged) == 0 &&
            ::fstatat(directory_, name_.c_str(), &named, AT_SYMLINK_NOFOLLOW) == 0 &&
            staged.st_dev == named.st_dev && staged.st_ino == named.st_ino) {
            (void)::unlinkat(directory_, name_.c_str(), AT_REMOVEDIR);
        }
    }

    MarkerTemp(const MarkerTemp&) = delete;
    MarkerTemp& operator=(const MarkerTemp&) = delete;
    MarkerTemp(MarkerTemp&&) = delete;
    MarkerTemp& operator=(MarkerTemp&&) = delete;

    void publish(const char* name, std::string_view data) {
        file_ = core::UniqueFd(
            ::openat(stage_.get(), payload, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
        if (!file_.valid()) {
            fail("cannot create marker temporary file for", path_);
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
        if (::renameat(stage_.get(), payload, directory_, name) != 0) {
            fail("cannot publish", path_);
        }
    }

private:
    static constexpr const char* payload = "marker";
    int directory_;
    fs::path path_;
    std::string name_;
    core::UniqueFd stage_;
    core::UniqueFd file_;
};

} // namespace

void write_marker_files(const std::filesystem::path& root, std::string_view json) {
    const auto path = root / ".ulsp";
    const core::UniqueFd checkout(::open(root.c_str(), search_flags));
    if (!checkout.valid()) {
        fail("cannot open workspace root", root);
    }
    core::UniqueFd directory(::openat(checkout.get(), ".ulsp", O_RDONLY | dir_flags));
    if (!directory.valid() && errno == ENOENT) {
        if (::mkdirat(checkout.get(), ".ulsp", 0777) != 0 && errno != EEXIST) {
            fail("cannot create marker directory", path);
        }
        directory = core::UniqueFd(::openat(checkout.get(), ".ulsp", O_RDONLY | dir_flags));
    }
    if (!directory.valid()) {
        fail("cannot open marker directory", path);
    }
    MarkerTemp(directory.get(), path / ".gitignore").publish(".gitignore", "*\n");
    MarkerTemp(directory.get(), path / "index.json").publish("index.json", json);
    (void)::fsync(directory.get());
}

} // namespace ulsp::cache::detail
