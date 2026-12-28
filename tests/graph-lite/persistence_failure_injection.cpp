// Test-only syscall interposition for persistence failure paths.
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace {
bool fail(const char* name) {
    const char* stage = std::getenv("GRAPH_LITE_TEST_FAILURE");
    return stage && std::strcmp(stage, name) == 0;
}

// Crash simulation: once armed, the Nth filesystem call made by the process
// dies with SIGKILL before it runs — no destructor, no flush, no cleanup.
std::atomic<long> kill_at{0};
std::atomic<long> calls{0};

// Fault sweep: once armed, the Nth filesystem call fails with EIO, or with the
// error it was armed with, instead of running, and its name is kept so a test
// can tell which one it was.
std::atomic<long> fail_at{0};
std::atomic<int> fail_with{EIO};
std::atomic<const char*> faulted{nullptr};

// What another process does to the file while a load reads it: once armed, runs
// before the Nth call of one name.
void (*meddle)() = nullptr;
const char* meddle_call = nullptr;
long meddle_countdown = 0;

// How often the calls of one name were made.
const char* counted_call = nullptr;
long counted = 0;

void let_meddle(const char* name) {
    if (meddle != nullptr && std::strcmp(name, meddle_call) == 0 && --meddle_countdown == 0)
        std::exchange(meddle, nullptr)();
}

// True when this call is the one to fail, errno set.
[[nodiscard]] bool step(const char* name) {
    let_meddle(name);
    if (counted_call != nullptr && std::strcmp(name, counted_call) == 0)
        ++counted;
    const long kill_target = kill_at.load();
    const long fail_target = fail_at.load();
    if (kill_target <= 0 && fail_target <= 0)
        return false;
    const long call = calls.fetch_add(1) + 1;
    if (call == kill_target)
        ::raise(SIGKILL);
    if (call != fail_target)
        return false;
    faulted.store(name);
    errno = fail_with.load();
    return true;
}

// Bytes a full disk still takes; negative: it is not full.
std::atomic<long> disk_left{-1};

// How a filesystem without renameat2's RENAME_NOREPLACE refuses it; 0: it has it.
std::atomic<int> rename_refusal{0};

// How fstat refuses an open file; 0: it does not.
std::atomic<int> stat_refusal{0};
} // namespace

extern "C" void graph_lite_test_enable_interposition() {}

// Arms the crash at the `step`th interposed call from now (1-based).
extern "C" void graph_lite_test_kill_at_step(long target) {
    calls.store(0);
    kill_at.store(target);
}

// Arms the fault at the `target`th interposed call from now (1-based); 0 disarms.
extern "C" void graph_lite_test_fail_at_step(long target) {
    calls.store(0);
    faulted.store(nullptr);
    fail_with.store(EIO);
    fail_at.store(target);
}

// The same, failing the way a call ended by a signal does.
extern "C" void graph_lite_test_interrupt_at_step(long target) {
    graph_lite_test_fail_at_step(target);
    fail_with.store(EINTR);
}

// The same, failing as the kernel does where a page of the file cannot be had.
extern "C" void graph_lite_test_fault_at_step(long target) {
    graph_lite_test_fail_at_step(target);
    fail_with.store(EFAULT);
}

// Runs `act` before the `nth` call of `name` from now (1-based), once; null
// disarms. True if an armed one has run or none was armed.
extern "C" bool graph_lite_test_meddle(const char* name, long nth, void (*act)()) {
    const bool ran = meddle == nullptr;
    meddle_call = name;
    meddle_countdown = nth;
    meddle = act;
    return ran;
}

// Counts the calls of `name` from now on; null stops. How many the last name had.
extern "C" long graph_lite_test_count(const char* name) {
    counted_call = name;
    return std::exchange(counted, 0);
}

// From now on writes find room for `bytes` more, then ENOSPC; negative: no limit.
extern "C" void graph_lite_test_disk_bytes(long bytes) {
    disk_left.store(bytes);
}

extern "C" void graph_lite_test_refuse_renames(int error) {
    rename_refusal.store(error);
}

extern "C" void graph_lite_test_refuse_stats(int error) {
    stat_refusal.store(error);
}

// The call the armed fault hit, or null when the sweep ran past the last one.
extern "C" const char* graph_lite_test_faulted_call() {
    return faulted.load();
}

extern "C" int mkdirat(int dir, const char* path, mode_t mode) {
    if (step("mkdirat"))
        return -1;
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
    if (step("write"))
        return -1;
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
    if (const long left = disk_left.load(); left >= 0) {
        if (left == 0 && size > 0) {
            errno = ENOSPC;
            return -1;
        }
        size = std::min(size, static_cast<size_t>(left));
        disk_left.store(left - static_cast<long>(size));
    }
    return real(fd, data, size);
}

extern "C" ssize_t pread(int fd, void* data, size_t size, off_t offset) {
    if (step("pread"))
        return -1;
    using Function = ssize_t (*)(int, void*, size_t, off_t);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "pread"));
    return real(fd, data, size, offset);
}

extern "C" int madvise(void* address, size_t length, int advice) noexcept {
    constexpr int kPopulateRead = 22; // MADV_POPULATE_READ, which older C libraries do not name
    if (advice == kPopulateRead && step("madvise_populate"))
        return -1;
    using Function = int (*)(void*, size_t, int);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "madvise"));
    return real(address, length, advice);
}

extern "C" int fsync(int fd) {
    struct stat info {};

    const bool known = ::fstat(fd, &info) == 0;
    if (step(known && S_ISDIR(info.st_mode) ? "fsync_directory" : "fsync_file"))
        return -1;
    if (known && ((S_ISDIR(info.st_mode) && fail("directory_sync")) ||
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

// No step of a sweep: fsync and close above and below ask it for themselves.
extern "C" int fstat(int fd, struct stat* info) {
    let_meddle("fstat");
    if (const int error = stat_refusal.load(); error != 0) {
        errno = error;
        return -1;
    }
    using Function = int (*)(int, struct stat*);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "fstat"));
    return real(fd, info);
}

extern "C" int renameat(int from_dir, const char* from, int to_dir, const char* to) {
    if (step("renameat"))
        return -1;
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
    if (step("fstatat"))
        return -1;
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
    if (step("open"))
        return -1;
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
    if (step("openat"))
        return -1;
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
    if (step("unlinkat"))
        return -1;
    using Function = int (*)(int, const char*, int);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "unlinkat"));
    return real(dir, path, flags);
}

extern "C" int linkat(int from_dir, const char* from, int to_dir, const char* to, int flags) {
    if (step("linkat"))
        return -1;
    using Function = int (*)(int, const char*, int, const char*, int);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "linkat"));
    return real(from_dir, from, to_dir, to, flags);
}

extern "C" int close(int fd) {
    struct stat info {};

    const bool file = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
    const bool failed = step(file ? "close_file" : "close");
    using Function = int (*)(int);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "close"));
    const int result = real(fd); // a close that reports an error still closed
    if (failed)
        errno = EIO;
    return failed ? -1 : result;
}

// renameat2 is reached through syscall(2); every argument is forwarded as is.
extern "C" long syscall(long number, ...) {
    if (step("syscall"))
        return -1;
    if (const int error = rename_refusal.load(); number == SYS_renameat2 && error != 0) {
        errno = error;
        return -1;
    }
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
