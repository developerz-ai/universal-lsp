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

enum class Ended : std::uint8_t { killed, by_itself, not_traced };

/// Runs `body` in a process of its own, which stands still right before its `nth` change of a disk
/// while `then` is called. That says whether it goes on; else it is killed there. `body` says with
/// false that it could not even begin.
template <class Body, class Then>
Ended stop_before_change(int nth, const Body& body, const Then& then) {
    const auto child = ::fork();
    if (child == 0) {
        if (::syscall(SYS_ptrace, PTRACE_TRACEME, 0, 0, 0) != 0) {
            ::_exit(2);
        }
        ::raise(SIGSTOP); // until the parent has said what it wants to see
        ::_exit(body() ? 0 : 2);
    }
    int status = 0;
    const auto next = [&] { return ::waitpid(child, &status, 0) == child; };
    if (child < 0 || !next() || !WIFSTOPPED(status)) {
        return Ended::not_traced;
    }
    constexpr long options = PTRACE_O_TRACESYSGOOD | PTRACE_O_EXITKILL;
    ::syscall(SYS_ptrace, PTRACE_SETOPTIONS, child, 0, options);
    for (int changes = 0;;) {
        if (::syscall(SYS_ptrace, PTRACE_SYSCALL, child, 0, 0) != 0 || !next()) {
            return Ended::not_traced;
        }
        if (WIFEXITED(status)) {
            return WEXITSTATUS(status) == 0 ? Ended::by_itself : Ended::not_traced;
        }
        if (!WIFSTOPPED(status) || WSTOPSIG(status) != (SIGTRAP | 0x80)) {
            continue; // a signal, which is none of ours
        }
        ptrace_syscall_info info{};
        ::syscall(SYS_ptrace, PTRACE_GET_SYSCALL_INFO, child, sizeof(info), &info);
        if (info.op == PTRACE_SYSCALL_INFO_ENTRY && changes_a_disk(info) && ++changes == nth &&
            !then()) {
            ::kill(child, SIGKILL);
            return next() ? Ended::killed : Ended::not_traced;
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
