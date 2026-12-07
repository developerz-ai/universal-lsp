// Test-only syscall interposition for persistence failure paths.
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdarg>
#include <cstdlib>
#include <cstring>

namespace {
bool fail(const char* name) {
    const char* stage = std::getenv("GRAPH_LITE_TEST_FAILURE");
    return stage && std::strcmp(stage, name) == 0;
}

// Crash simulation: once armed, the Nth filesystem call made by the process
// dies with SIGKILL before it runs — no destructor, no flush, no cleanup.
std::atomic<long> kill_at{0};
std::atomic<long> calls{0};

void step() {
    const long target = kill_at.load();
    if (target > 0 && calls.fetch_add(1) + 1 == target)
        ::raise(SIGKILL);
}
} // namespace

extern "C" void graph_lite_test_enable_interposition() {}

// Arms the crash at the `step`th interposed call from now (1-based).
extern "C" void graph_lite_test_kill_at_step(long target) {
    calls.store(0);
    kill_at.store(target);
}

extern "C" int mkdirat(int dir, const char* path, mode_t mode) {
    step();
    using Function = int (*)(int, const char*, mode_t);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "mkdirat"));
    const int result = real(dir, path, mode);
    if (result == 0 && fail("interrupt_creation"))
        ::_exit(42);
    if (result == 0 && fail("swap_staging")) {
        const char* victim = std::getenv("GRAPH_LITE_TEST_VICTIM");
        if (!victim || ::unlinkat(dir, path, AT_REMOVEDIR) != 0 ||
            ::symlinkat(victim, dir, path) != 0)
            ::_exit(43);
    }
    return result;
}

extern "C" ssize_t write(int fd, const void* data, size_t size) {
    step();
    using Function = ssize_t (*)(int, const void*, size_t);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "write"));
    if (fail("short_write")) {
        static bool wrote = false;
        if (!wrote && size > 1) {
            wrote = true;
            return real(fd, data, size / 2);
        }
        errno = EIO;
        return -1;
    }
    if (fail("write")) {
        errno = EIO;
        return -1;
    }
    return real(fd, data, size);
}

extern "C" int fsync(int fd) {
    step();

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

extern "C" int renameat(int from_dir, const char* from, int to_dir, const char* to) {
    step();
    if (fail("rename")) {
        errno = EIO;
        return -1;
    }
    using Function = int (*)(int, const char*, int, const char*);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "renameat"));
    if (fail("move_parent")) {
        const char* parent = std::getenv("GRAPH_LITE_TEST_PARENT");
        const char* moved = std::getenv("GRAPH_LITE_TEST_MOVED");
        if (!parent || !moved || real(AT_FDCWD, parent, AT_FDCWD, moved) != 0 ||
            ::mkdir(parent, 0700) != 0)
            return -1;
    }
    return real(from_dir, from, to_dir, to);
}

extern "C" int fstatat(int dir, const char* path, struct stat* info, int flags) {
    using Function = int (*)(int, const char*, struct stat*, int);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "fstatat"));
    const int result = real(dir, path, info, flags);
    const char* ready_value = std::getenv("GRAPH_LITE_TEST_BARRIER_READY");
    static int missing = 0;
    if (result < 0 && errno == ENOENT && std::strcmp(path, "snapshot") == 0 && ready_value &&
        ++missing == 2) {
        const int ready = std::atoi(ready_value);
        const int release = std::atoi(std::getenv("GRAPH_LITE_TEST_BARRIER_RELEASE"));
        char token = 'x';
        if (::write(ready, &token, 1) != 1 || ::read(release, &token, 1) != 1)
            ::_exit(44);
        errno = ENOENT;
    }
    if (result == 0 && fail("different_owner"))
        info->st_uid = ::geteuid() == 0 ? 1 : 0;
    return result;
}

extern "C" int open(const char* path, int flags, ...) {
    step();
    if (fail("directory_open") && (flags & O_DIRECTORY) != 0) {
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

extern "C" int openat(int dir, const char* path, int flags, ...) {
    step();
    mode_t mode = 0;
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        mode = static_cast<mode_t>(va_arg(args, int));
        va_end(args);
    }
    using Function = int (*)(int, const char*, int, ...);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "openat"));
    return real(dir, path, flags, mode);
}

extern "C" int unlinkat(int dir, const char* path, int flags) {
    step();
    using Function = int (*)(int, const char*, int);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "unlinkat"));
    return real(dir, path, flags);
}

extern "C" int linkat(int from_dir, const char* from, int to_dir, const char* to, int flags) {
    step();
    using Function = int (*)(int, const char*, int, const char*, int);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "linkat"));
    return real(from_dir, from, to_dir, to, flags);
}

extern "C" int close(int fd) {
    step();
    using Function = int (*)(int);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "close"));
    return real(fd);
}

// renameat2 is reached through syscall(2); every argument is forwarded as is.
extern "C" long syscall(long number, ...) {
    step();
    va_list args;
    va_start(args, number);
    long a[6];
    for (long& value : a)
        value = va_arg(args, long);
    va_end(args);
    using Function = long (*)(long, ...);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "syscall"));
    return real(number, a[0], a[1], a[2], a[3], a[4], a[5]);
}
