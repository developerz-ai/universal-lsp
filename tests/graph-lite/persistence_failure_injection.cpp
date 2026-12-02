// Test-only syscall interposition for persistence failure paths.
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdarg>
#include <cstdlib>
#include <cstring>

namespace {
bool fail(const char* name) {
    const char* stage = std::getenv("GRAPH_LITE_TEST_FAILURE");
    return stage && std::strcmp(stage, name) == 0;
}
} // namespace

extern "C" ssize_t write(int fd, const void* data, size_t size) {
    if (fail("write")) {
        errno = EIO;
        return -1;
    }
    using Function = ssize_t (*)(int, const void*, size_t);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "write"));
    return real(fd, data, size);
}

extern "C" int fsync(int fd) {
    struct stat info {};

    if (::fstat(fd, &info) == 0 && ((S_ISDIR(info.st_mode) && fail("directory_sync")) ||
                                    (S_ISREG(info.st_mode) && fail("file_sync")))) {
        errno = EIO;
        return -1;
    }
    using Function = int (*)(int);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "fsync"));
    return real(fd);
}

extern "C" int rename(const char* from, const char* to) {
    if (fail("rename")) {
        errno = EIO;
        return -1;
    }
    using Function = int (*)(const char*, const char*);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "rename"));
    return real(from, to);
}

extern "C" int stat(const char* path, struct stat* info) {
    using Function = int (*)(const char*, struct stat*);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "stat"));
    const int result = real(path, info);
    if (result == 0 && fail("different_owner"))
        info->st_uid = ::geteuid() == 0 ? 1 : 0;
    return result;
}

extern "C" int open(const char* path, int flags, ...) {
    if (fail("directory_open") && flags == O_RDONLY) {
        errno = EIO;
        return -1;
    }
    mode_t mode = 0;
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        mode = static_cast<mode_t>(va_arg(args, int));
        va_end(args);
    }
    using Function = int (*)(const char*, int, ...);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "open"));
    return real(path, flags, mode);
}
