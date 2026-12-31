// A process of a test's own on Linux: one that is stopped or killed before a chosen change of the
// disk, or whose kernel refuses a call, as a disk does that cannot do it.
#ifndef ULSP_TESTS_ENGINE_EDIT_LINUX_PROCESS_HPP
#define ULSP_TESTS_ENGINE_EDIT_LINUX_PROCESS_HPP

#if defined(__linux__)
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/ptrace.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace ulsp::test {

/// Has the kernel answer `call` with `error` from now on, for this process and its children. False:
/// it lets nobody ask for that.
inline bool refuse(long call, int error) {
    const auto step = [](int code, std::uint32_t k, std::uint8_t yes = 0, std::uint8_t no = 0) {
        return sock_filter{static_cast<std::uint16_t>(code), yes, no, k};
    };
    std::array<sock_filter, 4> program{
        step(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        step(BPF_JMP | BPF_JEQ | BPF_K, static_cast<std::uint32_t>(call), 0, 1),
        step(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | static_cast<std::uint32_t>(error)),
        step(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)};
    const sock_fprog filter{static_cast<unsigned short>(program.size()), program.data()};
    return ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
           ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
}

/// Whether the system call changes a disk, or may.
inline bool changes_a_disk(const ptrace_syscall_info& info) {
    switch (info.entry.nr) {
#if defined(SYS_rename)
    case SYS_rename:
#endif
#if defined(SYS_renameat)
    case SYS_renameat:
#endif
    case SYS_renameat2:
#if defined(SYS_link)
    case SYS_link:
#endif
    case SYS_linkat:
#if defined(SYS_unlink)
    case SYS_unlink:
    case SYS_rmdir:
#endif
    case SYS_unlinkat:
#if defined(SYS_mkdir)
    case SYS_mkdir:
#endif
    case SYS_mkdirat:
    case SYS_fchmod:
    case SYS_fchown:
        return true;
    case SYS_openat:
        return (info.entry.args[2] & O_CREAT) != 0;
    case SYS_write:
        return info.entry.args[0] > STDERR_FILENO;
    default:
        return false;
    }
}

/// What the code under test did in a process of its own.
enum class Went : std::uint8_t {
    well,
    wrong,   // not what the test wants of it
    nowhere, // the system lets it not even begin
};

enum class Ended : std::uint8_t {
    killed, // where it was to be
    by_itself,
    failed,     // it went wrong, or a signal ended it: a crash
    not_traced, // this system lets no process be watched, or refuses no call for one
};

/// Runs `body`, which says how it Went, in a process of its own. That stands still right before its
/// `nth` change of a disk while `then` is called, which says whether it goes on; else it is killed
/// there.
template <class Body, class Then>
Ended stop_before_change(int nth, const Body& body, const Then& then) {
    constexpr int nowhere = 77;
    const auto child = ::fork();
    if (child == 0) {
        if (::syscall(SYS_ptrace, PTRACE_TRACEME, 0, 0, 0) != 0) {
            ::_exit(nowhere);
        }
        ::raise(SIGSTOP); // until the parent has said what it wants to see
        const Went went = body();
        ::_exit(went == Went::well ? 0 : went == Went::wrong ? 1 : nowhere);
    }
    if (child < 0) {
        return Ended::not_traced;
    }
    int status = 0;
    const auto next = [&] { return ::waitpid(child, &status, 0) == child; };
    const auto end = [&](Ended ended) {
        ::kill(child, SIGKILL);
        while (next() && WIFSTOPPED(status)) {
        }
        return ended;
    };
    if (!next() || !WIFSTOPPED(status)) {
        return Ended::not_traced; // it has ended by itself
    }
    constexpr long options = PTRACE_O_TRACESYSGOOD | PTRACE_O_EXITKILL;
    if (::syscall(SYS_ptrace, PTRACE_SETOPTIONS, child, 0, options) != 0) {
        return end(Ended::not_traced);
    }
    int its_own = 0; // the signal that it stopped for has to reach it
    for (int changes = 0;;) {
        if (::syscall(SYS_ptrace, PTRACE_SYSCALL, child, 0, its_own) != 0 || !next()) {
            return end(Ended::not_traced);
        }
        if (WIFEXITED(status)) {
            const int code = WEXITSTATUS(status);
            return code == 0         ? Ended::by_itself
                   : code == nowhere ? Ended::not_traced
                                     : Ended::failed;
        }
        if (WIFSIGNALED(status)) {
            return Ended::failed;
        }
        its_own = WSTOPSIG(status);
        if (its_own != (SIGTRAP | 0x80)) {
            continue;
        }
        its_own = 0; // it is before or behind a system call
        ptrace_syscall_info info{};
        if (::syscall(SYS_ptrace, PTRACE_GET_SYSCALL_INFO, child, sizeof(info), &info) <= 0) {
            return end(Ended::not_traced); // before Linux 5.3
        }
        if (info.op == PTRACE_SYSCALL_INFO_ENTRY && changes_a_disk(info) && ++changes == nth &&
            !then()) {
            return end(Ended::killed);
        }
    }
}

/// Runs `body` in a process of its own that is killed right before its `nth` change of a disk, as
/// SIGKILL or a crash would: no destructor runs, and nothing is flushed.
template <class Body>
Ended kill_before_change(int nth, const Body& body) {
    return stop_before_change(nth, body, [] { return false; });
}

} // namespace ulsp::test

#endif // defined(__linux__)

#endif // ULSP_TESTS_ENGINE_EDIT_LINUX_PROCESS_HPP
