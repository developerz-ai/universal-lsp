// Atomic durable replacement. A complete file is written beside the destination,
// flushed, renamed over it in one directory-atomic operation, and the directory
// flushed. A crash leaves either the complete old file or the complete new one.
#include "persistence.hpp"

#include <cerrno>
#include <string>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#endif

namespace graph_lite::internal {
int replace_file_atomically(const char* path, const std::vector<unsigned char>& bytes) {
#ifdef _WIN32
    // Windows builds are not a supported target today; fail loudly rather than
    // silently writing a file that is not durable.
    return ENOSYS;
#else
    std::string temporary = std::string(path) + ".tmp.XXXXXX";
    int fd = ::mkstemp(temporary.data());
    if (fd < 0)
        return errno;

    struct stat destination {};

    if (::stat(path, &destination) == 0) {
        if (destination.st_uid != ::geteuid()) {
            ::close(fd);
            ::unlink(temporary.c_str());
            return EPERM;
        }
        if (::fchmod(fd, destination.st_mode & 0600) != 0) {
            const int error = errno;
            ::close(fd);
            ::unlink(temporary.c_str());
            return error;
        }
    } else if (errno != ENOENT) {
        const int error = errno;
        ::close(fd);
        ::unlink(temporary.c_str());
        return error;
    }
    size_t written = 0;
    while (written < bytes.size()) {
        const ssize_t n = ::write(fd, bytes.data() + written, bytes.size() - written);
        if (n <= 0) {
            const int error = n == 0 ? EIO : errno;
            ::close(fd);
            ::unlink(temporary.c_str());
            return error;
        }
        written += static_cast<size_t>(n);
    }
    if (::fsync(fd) != 0) {
        const int error = errno;
        ::close(fd);
        ::unlink(temporary.c_str());
        return error;
    }
    if (::close(fd) != 0) {
        const int error = errno;
        ::unlink(temporary.c_str());
        return error;
    }
    if (::rename(temporary.c_str(), path) != 0) {
        const int error = errno;
        ::unlink(temporary.c_str());
        return error;
    }
    std::string parent = path;
    const size_t slash = parent.find_last_of('/');
    parent = slash == std::string::npos ? std::string(".")
                                        : (slash == 0 ? std::string("/") : parent.substr(0, slash));
    int directory = ::open(parent.c_str(), O_RDONLY);
    if (directory < 0)
        return errno;
    const int result = ::fsync(directory) == 0 ? 0 : errno;
    ::close(directory);
    return result;
#endif
}

} // namespace graph_lite::internal
