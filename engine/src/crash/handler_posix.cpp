#include "crash/unwind.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/crash/build.hpp"
#include "engine/crash/crash.hpp"
#include "engine/crash/files.hpp"
#include "engine/version.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#if defined(__APPLE__)
#include <sys/acl.h>
#include <sys/types.h>

#include <memory>
#include <type_traits>
#endif
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <ctime>
#include <exception>
#include <string>

#if defined(__linux__)
#include <sys/syscall.h>
#endif

namespace ulsp::crash {
namespace detail {

bool say_to(int fd, std::string_view text) noexcept {
    // O_NONBLOCK for the length of this write: a full pipe is EAGAIN, which skips
    // the rest, never a wait. Readiness from poll() would be no promise: another
    // writer can fill the pipe between the poll and the write. The flag lives on
    // the open file description, shared with whoever else holds this stderr (a
    // dup() shares it too), so it is put back at once.
    const int flags = ::fcntl(fd, F_GETFL);
    const bool was_blocking = flags >= 0 && (flags & O_NONBLOCK) == 0;
    if (flags < 0 || (was_blocking && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0)) {
        return false;
    }
    // SIGPIPE blocked for the write: a reader that has gone is EPIPE, not the end of
    // the process. One this write raises is taken back before the mask is.
    sigset_t pipe_only;
    sigemptyset(&pipe_only);
    sigaddset(&pipe_only, SIGPIPE);
    sigset_t before;
    ::pthread_sigmask(SIG_BLOCK, &pipe_only, &before);
    sigset_t pending;
    sigemptyset(&pending);
    ::sigpending(&pending);
    const bool already_pending = sigismember(&pending, SIGPIPE) == 1;
    bool all = true;
    while (!text.empty()) {
        const ssize_t put = ::write(fd, text.data(), text.size());
        if (put < 0 && errno == EINTR) {
            continue;
        }
        if (put <= 0) {
            all = false; // EAGAIN: nobody reads; EPIPE: nobody will
            break;
        }
        text.remove_prefix(static_cast<std::size_t>(put));
    }
    sigemptyset(&pending);
    ::sigpending(&pending);
    if (!already_pending && sigismember(&pending, SIGPIPE) == 1) {
        int taken = 0;
        ::sigwait(&pipe_only, &taken); // pending: returns at once
    }
    ::pthread_sigmask(SIG_SETMASK, &before, nullptr);
    if (was_blocking) {
        (void)::fcntl(fd, F_SETFL, flags);
    }
    return all;
}

bool from_a_fault(int si_code) noexcept {
#if defined(__APPLE__)
    return si_code > 0 && si_code < SI_USER;
#else
    return si_code > 0;
#endif
}

bool say(std::string_view text) noexcept {
    return say_to(STDERR_FILENO, text);
}

} // namespace detail

namespace {

using detail::state;

#if defined(ULSP_SANITIZED)
constexpr bool sanitized = true; // its handlers say more than ours: install nothing
#else
constexpr bool sanitized = false;
#endif

/// The longest crash directory there is room for.
using PathText = detail::FixedText<1024>;

struct FatalSignal {
    int number;
    std::string_view name;
};

constexpr std::array fatal_signals{FatalSignal{SIGSEGV, "SIGSEGV"}, FatalSignal{SIGBUS, "SIGBUS"},
                                   FatalSignal{SIGILL, "SIGILL"},   FatalSignal{SIGFPE, "SIGFPE"},
                                   FatalSignal{SIGABRT, "SIGABRT"}, FatalSignal{SIGTRAP, "SIGTRAP"},
                                   FatalSignal{SIGSYS, "SIGSYS"}};

/// The stack a signal is handled on; a multiple of every page size in use.
constexpr std::size_t signal_stack_bytes = std::size_t{64} << 10;

constinit std::atomic<bool> installed{false};
/// The crash directory, checked by core::OwnedDir at install (its ACL too, which
/// a signal handler could not check) and held open from then on: the handler
/// creates its file relative to it. Never closed: a crash during exit is
/// recorded too, and a closed number could be reused for another directory.
constinit std::atomic<int> crash_directory{-1};
#if defined(__APPLE__)
/// An empty extended ACL, as a filesec built at install: `fchmodx_np` hands it to
/// the kernel as it is, where acl_set_fd_np would build one per call. Applied to
/// each crash file before it is written, so an entry the directory passes on to
/// new files (an inheritable grant added after install) never reaches one.
constinit filesec_t no_extended_acl = nullptr;
#endif

std::uint64_t now_ms() noexcept {
    timespec t{};
    ::clock_gettime(CLOCK_MONOTONIC, &t);
    return (static_cast<std::uint64_t>(t.tv_sec) * 1000) +
           (static_cast<std::uint64_t>(t.tv_nsec) / 1'000'000);
}

void write_all(int fd, std::string_view text) noexcept {
    while (!text.empty()) {
        const ssize_t put = ::write(fd, text.data(), text.size());
        if (put <= 0) {
            if (put < 0 && errno == EINTR) {
                continue;
            }
            return; // a full disk: what is there stays
        }
        text.remove_prefix(static_cast<std::size_t>(put));
    }
}

/// Ours alone: nothing is written through a directory somebody else controls.
bool is_private(int directory) noexcept {
    struct stat st {};

    return ::fstat(directory, &st) == 0 && st.st_uid == ::geteuid() && (st.st_mode & 0022U) == 0;
}

int open_in_private_directory(const char* name) noexcept {
    const int directory = crash_directory.load();
    if (directory < 0 || !is_private(directory)) {
        return -1;
    }
    const int file =
        ::openat(directory, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
#if defined(__APPLE__)
    if (file >= 0 && (no_extended_acl == nullptr || ::fchmodx_np(file, no_extended_acl) != 0)) {
        // Inherited entries it cannot shed: it goes, empty. The descriptor stays
        // open; the process is ending.
        (void)::unlinkat(directory, name, 0);
        return -1;
    }
#endif
    return file;
}

/// Creates the crash file; -1 when that fails.
int create_file(const char* name) noexcept {
    const int file = open_in_private_directory(name);
    if (file >= 0 || errno != EMFILE) {
        return file;
    }
    // Out of descriptors, perhaps why we are here. The process is done talking.
    ::close(STDIN_FILENO);
    ::close(STDOUT_FILENO);
    return open_in_private_directory(name);
}

/// The crash being handled. One per process: its thread is the only writer.
struct Handling {
    std::atomic<std::uint64_t> thread{0};
    int signal = 0;
    siginfo_t info{};
    int file = -1;
    PathText name;
    detail::RecordText text;
    detail::Frames frames;
};

constinit Handling handling;

/// Lets `handling.signal` end the process as if nobody had handled it. Returns:
/// the signal arrives when the handler has, with the interrupted registers in the
/// core dump, and (Linux) with the kernel's own description of it.
void die_on_return() noexcept {
    struct sigaction fallback {};

    fallback.sa_handler = SIG_DFL;
    ::sigaction(handling.signal, &fallback, nullptr);
    sigset_t only; // unqualified calls: macOS has these two as macros
    sigemptyset(&only);
    sigaddset(&only, handling.signal);
    ::pthread_sigmask(SIG_BLOCK, &only, nullptr);
#if defined(__linux__)
    if (::syscall(SYS_rt_tgsigqueueinfo, ::getpid(), ::syscall(SYS_gettid), handling.signal,
                  &handling.info) == 0) {
        return;
    }
#else
    // End here, fault or not. Returning to fault again needs to know a fault from
    // a sent signal, and macOS gives `kill -SEGV` a fault's si_code: the daemon
    // lived on after one (CI stack sample, no thread in this handler). The crash
    // file already holds the interrupted stack; only a core dump loses its registers.
    ::pthread_sigmask(SIG_UNBLOCK, &only, nullptr);
    ::raise(handling.signal);
    ::_exit(128 + handling.signal); // unreachable while the default action ends us
#endif
    ::raise(handling.signal);
}

std::string_view name_of(int signal) noexcept {
    for (const FatalSignal& known : fatal_signals) {
        if (known.number == signal) {
            return known.name;
        }
    }
    return "signal";
}

bool has_fault_address(int signal) noexcept {
    return signal == SIGSEGV || signal == SIGBUS;
}

void record(void* context) noexcept {
    auto& h = handling;
    const std::int64_t now = ::time(nullptr);
    detail::crash_file_name(h.name, static_cast<std::uint64_t>(now),
                            static_cast<std::uint64_t>(::getpid()));
    h.file = create_file(h.name.c_str());

    detail::Event event;
    event.name = name_of(h.signal);
    event.number = static_cast<std::uint64_t>(h.signal);
    event.unix_seconds = now;
    event.uptime_ms = now_ms() - state().started_ms;
    const auto fault = reinterpret_cast<std::uintptr_t>(h.info.si_addr);
    if (has_fault_address(h.signal) && detail::from_a_fault(h.info.si_code)) {
        event.fault = &fault; // a signal another process sent has none
    }
    detail::write_head(h.text, state(), event, activity);
    write_all(h.file, h.text.view());
    h.text.clear();

    if (state().terminating.load(std::memory_order_relaxed) == detail::this_thread_id()) {
        detail::write_frames(h.text, state().module, state().terminate_frames);
    } else {
        detail::unwind(context, state().module, h.frames);
        detail::write_frames(h.text, state().module, h.frames);
    }
    write_all(h.file, h.text.view());
}

void on_signal(int signal, siginfo_t* info, void* context) {
    std::uint64_t nobody = 0;
    const std::uint64_t me = detail::this_thread_id();
    if (!handling.thread.compare_exchange_strong(nobody, me)) {
        if (nobody != me) {
            for (;;) {
                ::pause(); // another thread is writing its crash; the process ends with it
            }
        }
        // The handler itself faulted: what is written stays, and the first signal counts.
        die_on_return();
        sigset_t none;
        sigemptyset(&none);
        ::pthread_sigmask(SIG_SETMASK, &none, nullptr); // now, not on return
        ::_exit(128 + handling.signal);
    }
    handling.signal = signal;
    handling.info = *info;
    record(context);
    // Nothing on stderr: the crash file, and the next `ulsp status`, are the
    // record. A write there could block, or die of SIGPIPE before the signal.
    die_on_return();
}

/// A signal stack for the calling thread; null when the system gives none (its
/// stack overflow then goes unrecorded).
void* use_signal_stack() noexcept {
    void* const memory = ::mmap(nullptr, signal_stack_bytes, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) {
        return nullptr;
    }
    stack_t stack{};
    stack.ss_sp = memory;
    stack.ss_size = signal_stack_bytes;
    ::sigaltstack(&stack, nullptr);
    return memory;
}

/// Makes the crash directory, owner-only, and holds it open once it proves ours
/// and private. Not: the handler records nothing.
void hold_directory(const std::filesystem::path& dir) {
    if (core::create_private_directories(dir)) {
        return; // nowhere to record: the handler writes nothing
    }
    const auto owned = core::OwnedDir::open(dir);
    if (!owned) {
        return;
    }
#if defined(__APPLE__)
    const std::unique_ptr<std::remove_pointer_t<acl_t>, decltype([](acl_t a) { ::acl_free(a); })>
        empty(::acl_init(0));
    filesec_t security = ::filesec_init();
    acl_t entries = empty.get();
    if (!empty || security == nullptr ||
        ::filesec_set_property(security, FILESEC_ACL, &entries) != 0) {
        return; // a crash file could inherit what it must not: none is written
    }
    no_extended_acl = security; // for the life of the process
#endif
    crash_directory = ::fcntl(owned->native(), F_DUPFD_CLOEXEC, 0);
}

} // namespace

void install(const std::filesystem::path& dir) noexcept {
    if constexpr (sanitized) {
        return;
    }
    try {
        if (installed.load()) {
            return;
        }
        hold_directory(dir);
    } catch (const std::exception&) {
        return; // no memory for a path: the process has other problems, and will say so
    }
    auto& s = state();
    s.started_ms = now_ms();
    s.module = detail::find_module();
    s.identity << "version: " << version_string() << "\ncommit: " << build_commit()
               << "\nbuild: " << (build_id().empty() ? "unknown" : build_id())
               << "\nplatform: " << build_platform() << "\n";
    use_signal_stack(); // the main thread's, for the life of the process
    for (const FatalSignal& fatal : fatal_signals) {
        struct sigaction action {};

        action.sa_sigaction = on_signal;
        action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
        ::sigaction(fatal.number, &action, nullptr);
    }
    std::set_terminate(detail::on_terminate);
    installed = true;
    prune_crash_files(dir);
}

void set_process(std::string_view kind, std::string_view verb) noexcept {
    state().process = kind;
    state().verb = verb;
}

ThreadScope::ThreadScope(std::string_view role) noexcept {
    activity.thread = role;
    if (installed.load(std::memory_order_relaxed)) {
        stack_ = use_signal_stack();
    }
}

ThreadScope::~ThreadScope() {
    if (stack_ != nullptr) {
        stack_t off{};
        off.ss_flags = SS_DISABLE;
        off.ss_size = signal_stack_bytes; // macOS refuses a size below its minimum, even here
        ::sigaltstack(&off, nullptr);
        ::munmap(stack_, signal_stack_bytes);
    }
}

} // namespace ulsp::crash
