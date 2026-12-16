#include "watch/marker_dir.hpp"

#include "engine/core/error.hpp"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <system_error>

namespace ulsp::watch {
namespace {

[[noreturn]] void fail(const std::string& path, const std::string& why) {
    throw core::IoError("watch::MarkerDir", "cannot use a directory like '" + path + "': " + why,
                        "check TMPDIR names a writable directory");
}

} // namespace

MarkerDir::MarkerDir(const std::filesystem::path& parent) {
    std::error_code ec;
    const auto real = std::filesystem::canonical(parent, ec);
    if (ec) {
        fail(parent.string(), ec.message());
    }
    path_ = (real / "ulsp-watch-XXXXXX").string();
    if (::mkdtemp(path_.data()) == nullptr) {
        fail(path_, std::system_category().message(errno));
    }
    dir_ = core::UniqueFd(::open(path_.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));

    struct stat info {};

    if (!dir_.valid() || ::fstat(dir_.get(), &info) != 0) {
        fail(path_, std::system_category().message(errno));
    }
    if (info.st_uid != ::geteuid() || (info.st_mode & (S_IRWXG | S_IRWXO)) != 0) {
        fail(path_, "another one was put in its place");
    }
    volume_ = info.st_dev;
    inode_ = info.st_ino;
}

MarkerDir::~MarkerDir() {
    if (in_place()) {
        ::rmdir(path_.c_str()); // never a symbolic link, nor a directory with anything in it
    }
}

bool MarkerDir::in_place() const noexcept {
    // The open descriptor keeps the inode: its number names no other directory.
    struct stat now {};

    return ::lstat(path_.c_str(), &now) == 0 && now.st_dev == volume_ && now.st_ino == inode_;
}

bool MarkerDir::put(std::uint64_t number) const noexcept {
    if (!in_place()) {
        return false;
    }
    const std::string name = std::to_string(number);
    const core::UniqueFd file(::openat(dir_.get(), name.c_str(),
                                       O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (!file.valid()) {
        return false;
    }
    if (::write(file.get(), ".", 1) != 1) {
        remove(number);
        return false;
    }
    return true;
}

void MarkerDir::remove(std::uint64_t number) const noexcept {
    ::unlinkat(dir_.get(), std::to_string(number).c_str(), 0);
}

} // namespace ulsp::watch
