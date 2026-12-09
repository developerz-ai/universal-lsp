#include "cache/marker_files.hpp"
#include "engine/core/handles.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>

namespace ulsp::cache::detail {
namespace {

namespace fs = std::filesystem;
constexpr int dir_flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;

[[noreturn]] void fail(std::string_view action, const fs::path& path) {
    marker_io_error(action, path, {errno, std::generic_category()});
}

class MarkerTemp {
public:
    MarkerTemp(int directory, const fs::path& path) : directory_(directory), path_(path) {
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            name_ = marker_temp_name(static_cast<std::uint64_t>(::getpid()));
            file_ = core::UniqueFd(
                ::openat(directory_, name_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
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
            (void)::unlinkat(directory_, name_.c_str(), 0);
        }
    }

    MarkerTemp(const MarkerTemp&) = delete;
    MarkerTemp& operator=(const MarkerTemp&) = delete;
    MarkerTemp(MarkerTemp&&) = delete;
    MarkerTemp& operator=(MarkerTemp&&) = delete;

    void publish(const char* name, std::string_view data) {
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
        if (::renameat(directory_, name_.c_str(), directory_, name) != 0) {
            fail("cannot publish", path_);
        }
        name_.clear();
    }

private:
    int directory_;
    fs::path path_;
    std::string name_;
    core::UniqueFd file_;
};

} // namespace

void write_marker_files(const std::filesystem::path& root, std::string_view json) {
    const auto path = root / ".ulsp";
    const core::UniqueFd checkout(::open(root.c_str(), dir_flags));
    if (!checkout.valid()) {
        fail("cannot open workspace root", root);
    }
    if (::mkdirat(checkout.get(), ".ulsp", 0777) != 0 && errno != EEXIST) {
        fail("cannot create marker directory", path);
    }
    const core::UniqueFd directory(::openat(checkout.get(), ".ulsp", dir_flags));
    if (!directory.valid()) {
        fail("cannot open marker directory", path);
    }
    MarkerTemp(directory.get(), path / ".gitignore").publish(".gitignore", "*\n");
    MarkerTemp(directory.get(), path / "index.json").publish("index.json", json);
    (void)::fsync(directory.get());
}

} // namespace ulsp::cache::detail
