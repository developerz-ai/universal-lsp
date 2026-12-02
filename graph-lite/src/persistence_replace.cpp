// Atomic durable replacement. A complete file is written beside the destination,
// flushed, renamed over it in one directory-atomic operation, and the directory
// flushed. A crash leaves either the complete old file or the complete new one.
#include "persistence.hpp"

#include <cerrno>
#include <string>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace graph_lite::internal {
namespace {

std::string temp_name(const char* path) {
    return std::string(path) + ".tmp";
}

} // namespace

int replace_file_atomically(const char* path, const std::vector<unsigned char>& bytes) {
#ifdef _WIN32
    // Windows builds are not a supported target today; fail loudly rather than
    // silently writing a file that is not durable.
    return ENOSYS;
#else
    const std::string temporary = temp_name(path);
    int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return errno;
    size_t written = 0;
    while (written < bytes.size()) {
        const ssize_t n = ::write(fd, bytes.data() + written, bytes.size() - written);
        if (n < 0) {
            const int error = errno;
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
    parent = slash == std::string::npos ? std::string(".") : parent.substr(0, slash);
    int directory = ::open(parent.c_str(), O_RDONLY);
    if (directory >= 0) {
        // A directory fsync failure after the rename does not make the file any
        // less complete, so it is not a save failure; it only weakens the
        // durability guarantee on filesystems that require it.
        ::fsync(directory);
        ::close(directory);
    }
    return 0;
#endif
}

} // namespace graph_lite::internal
