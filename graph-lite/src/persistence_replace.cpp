// Atomic durable replacement using one pinned destination directory.
#include "persistence.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <string>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/acl.h>
#endif
#ifdef __linux__
#include <linux/fs.h>
#include <sys/syscall.h>
#endif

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
    // Restrict names to portable ASCII and reserve the staging prefix after
    // case folding and punctuation removal, before creating any entry.
    std::string normalized;
    for (char byte : name) {
        auto c = static_cast<unsigned char>(byte);
        if (c >= 'A' && c <= 'Z')
            c = static_cast<unsigned char>(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            normalized += static_cast<char>(c);
        else if (c != '.' && c != '_' && c != '-')
            return EINVAL;
    }
    const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
    if (normalized.starts_with("graphlite") ||
        (normalized.size() >= 8 && normalized[0] == 'g' &&
         std::all_of(normalized.begin() + 1, normalized.begin() + 8, hex)))
        return EINVAL;
    const int directory = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0)
        return errno;

    struct DirectoryOwner {
        int fd;

        ~DirectoryOwner() {
            if (fd >= 0)
                ::close(fd);
        }
    } owner{directory};

    // Cleanup by name is safe only when untrusted users cannot rename entries.
    struct stat parent_info {};

    if (::fstat(directory, &parent_info) != 0)
        return errno;
    if (parent_info.st_uid != ::geteuid() || (parent_info.st_mode & 0022) != 0)
        return EPERM;
#ifdef __APPLE__
    acl_t parent_acl = ::acl_get_fd_np(directory, ACL_TYPE_EXTENDED);
    if (parent_acl != nullptr) {
        ::acl_free(parent_acl);
        return EPERM;
    }
    if (errno != ENOENT)
        return errno;
#endif

    static std::atomic<unsigned long long> sequence{0};
    std::string temporary;
    int staging = -1;
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        char short_name[9];
        std::snprintf(short_name, sizeof(short_name), "G%07X",
                      static_cast<unsigned>((static_cast<unsigned long long>(::getpid()) * 131 +
                                             sequence.fetch_add(1)) &
                                            0x0fffffff));
        temporary = short_name;
        if (::mkdirat(directory, temporary.c_str(), 0700) != 0) {
            if (errno == EEXIST)
                continue;
            break;
        }
        staging =
            ::openat(directory, temporary.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (staging < 0) {
            const int error = errno;
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            return error;
        }

        struct stat staged_dir {
        }, destination{};

        if (::fstat(staging, &staged_dir) != 0) {
            const int error = errno;
            ::close(staging);
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            return error;
        }
        if (staged_dir.st_uid != ::geteuid() || (staged_dir.st_mode & 0077) != 0) {
            ::close(staging);
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            return EPERM;
        }
#ifdef __APPLE__
        // Mode bits do not restrict a macOS extended ACL. Refuse inherited
        // entries rather than clearing them after another user could enter.
        acl_t acl = ::acl_get_fd_np(staging, ACL_TYPE_EXTENDED);
        if (acl != nullptr) {
            ::acl_free(acl);
            ::close(staging);
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            return EPERM;
        }
        if (errno != ENOENT) {
            const int error = errno;
            ::close(staging);
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            return error;
        }
#endif
        if (::fstatat(directory, name.c_str(), &destination, AT_SYMLINK_NOFOLLOW) == 0 &&
            destination.st_dev == staged_dir.st_dev && destination.st_ino == staged_dir.st_ino) {
            ::close(staging);
            staging = -1;
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            continue;
        }
        break;
    }
    if (staging < 0) {
        const int error = errno == 0 ? EEXIST : errno;
        return error;
    }
    int fd = ::openat(staging, "snapshot", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    const bool created = fd >= 0;
    auto abort = [&](int error) {
        if (fd >= 0)
            ::close(fd);
        if (created)
            ::unlinkat(staging, "snapshot", 0);
        ::close(staging);
        ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
        return error;
    };
    if (fd < 0)
        return abort(errno);

#ifdef __APPLE__
    if (::acl_delete_fd_np(fd, ACL_TYPE_EXTENDED) != 0 && errno != ENOENT)
        return abort(errno);
#endif

    struct stat destination {};

    const bool existing =
        ::fstatat(directory, name.c_str(), &destination, AT_SYMLINK_NOFOLLOW) == 0;
    if (existing) {
        if (!S_ISREG(destination.st_mode) || destination.st_uid != ::geteuid() ||
            (destination.st_mode & 0077) != 0)
            return abort(EPERM);
#ifdef __APPLE__
        const int old = ::openat(directory, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (old < 0)
            return abort(errno);
        acl_t acl = ::acl_get_fd_np(old, ACL_TYPE_EXTENDED);
        const int acl_error = errno;
        ::close(old);
        if (acl != nullptr) {
            ::acl_free(acl);
            return abort(EPERM);
        }
        if (acl_error != ENOENT)
            return abort(acl_error);
#endif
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
#ifdef __APPLE__
    if (::fcntl(fd, F_FULLFSYNC) != 0)
#else
    if (::fsync(fd) != 0)
#endif
        return abort(errno);
    if (::close(fd) != 0) {
        fd = -1;
        return abort(errno);
    }
    fd = -1;
    if (existing) {
        if (::renameat(staging, "snapshot", directory, name.c_str()) != 0)
            return abort(errno);
    } else {
#ifdef __linux__
        if (::syscall(SYS_renameat2, staging, "snapshot", directory, name.c_str(),
                      RENAME_NOREPLACE) != 0)
            return abort(errno);
#else
        if (::linkat(staging, "snapshot", directory, name.c_str(), 0) != 0)
            return abort(errno);
        if (::unlinkat(staging, "snapshot", 0) != 0)
            return abort(errno);
#endif
    }
    ::close(staging);
    ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
#ifdef __APPLE__
    const int result = ::fcntl(directory, F_FULLFSYNC) == 0 ? 0 : errno;
#else
    const int result = ::fsync(directory) == 0 ? 0 : errno;
#endif
    return result;
#endif
}
} // namespace graph_lite::internal
