// Atomic durable replacement using one pinned destination directory.
#include "persistence.hpp"

#include <cerrno>
#include <string>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#endif

namespace graph_lite::internal {
int replace_file_atomically(const char* path, const std::vector<unsigned char>& bytes) {
#ifdef _WIN32
    (void)path;
    (void)bytes;
    return ENOSYS;
#else
    const std::string target(path);
    const size_t slash = target.find_last_of('/');
    const std::string parent = slash == std::string::npos ? "."
                               : slash == 0               ? "/"
                                                          : target.substr(0, slash);
    const std::string name = slash == std::string::npos ? target : target.substr(slash + 1);
    if (name.empty() || name == "." || name == "..")
        return EINVAL;
    const int directory = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0)
        return errno;

    static std::atomic<unsigned long long> sequence{0};
    std::string temporary;
    int fd = -1;
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        temporary = ".graph-lite-" + std::to_string(::getpid()) + "-" +
                    std::to_string(sequence.fetch_add(1));
        // Never stage under the destination name itself: that would expose
        // partial bytes at the destination and delete them on a write failure.
        if (temporary == name)
            continue;
        fd = ::openat(directory, temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0 || errno != EEXIST)
            break;
    }
    if (fd < 0) {
        const int error = errno;
        ::close(directory);
        return error;
    }
    auto abort = [&](int error) {
        if (fd >= 0)
            ::close(fd);
        ::unlinkat(directory, temporary.c_str(), 0);
        ::close(directory);
        return error;
    };

    struct stat destination {};

    if (::fstatat(directory, name.c_str(), &destination, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(destination.st_mode) || destination.st_uid != ::geteuid() ||
            (destination.st_mode & 0077) != 0)
            return abort(EPERM);
        if (::fchmod(fd, destination.st_mode & 0600) != 0)
            return abort(errno);
    } else if (errno != ENOENT) {
        return abort(errno);
    }
    size_t written = 0;
    while (written < bytes.size()) {
        const ssize_t n = ::write(fd, bytes.data() + written, bytes.size() - written);
        if (n <= 0)
            return abort(n == 0 ? EIO : errno);
        written += static_cast<size_t>(n);
    }
    if (::fsync(fd) != 0)
        return abort(errno);
    if (::close(fd) != 0) {
        fd = -1;
        return abort(errno);
    }
    fd = -1;
    if (::renameat(directory, temporary.c_str(), directory, name.c_str()) != 0)
        return abort(errno);
    const int result = ::fsync(directory) == 0 ? 0 : errno;
    ::close(directory);
    return result;
#endif
}
} // namespace graph_lite::internal
