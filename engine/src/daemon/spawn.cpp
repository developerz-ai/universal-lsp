// The product's one process spawn (ADR 0013), pinned by path in
// scripts/lint/no-subprocess-allowlist.ts: the shim starting the shared
// daemon. It runs this same binary (`<self> daemon run`), never another tool.
#include "daemon/spawn.hpp"

#include "engine/core/error.hpp"

#include <cerrno>
#include <string>
#include <system_error>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <linux/close_range.h>
#include <sys/syscall.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace ulsp::daemon {

namespace fs = std::filesystem;

fs::path self_executable() {
#if defined(__linux__)
    std::error_code ec;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (ec) {
        throw core::IoError("daemon::self_executable",
                            "cannot read /proc/self/exe: " + ec.message(),
                            "mount /proc, or run with --no-daemon");
    }
    return exe;
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) {
        throw core::IoError("daemon::self_executable", "_NSGetExecutablePath failed",
                            "run with --no-daemon");
    }
    return fs::canonical(path.c_str());
#else
    throw core::ConfigError("daemon::self_executable", "the shared daemon is POSIX-only for now",
                            "run with --no-daemon (runner mode)");
#endif
}

void spawn_daemon(const fs::path& executable) {
#if defined(_WIN32)
    throw core::ConfigError("daemon::spawn_daemon",
                            "cannot start '" + executable.string() +
                                "': the shared daemon is not served on Windows yet",
                            "run with --no-daemon (runner mode)");
#else
    // Everything the children need is built before fork: after it, only
    // async-signal-safe calls (the parent may have other threads).
    const std::string exe = executable.string();
    const pid_t child = ::fork();
    if (child < 0) {
        throw core::IoError("daemon::spawn_daemon",
                            "fork failed: " + std::system_category().message(errno),
                            "raise the process limit, or run with --no-daemon");
    }
    if (child == 0) {
        ::setsid(); // no controlling terminal: the shim's session ending must not end the daemon
        const pid_t daemon = ::fork();
        if (daemon != 0) {
            ::_exit(daemon < 0 ? 1 : 0); // the daemon is re-parented; nobody waits on it
        }
        const int null = ::open("/dev/null", O_RDWR);
        if (null >= 0) {
            ::dup2(null, 0);
            ::dup2(null, 1);
            ::dup2(null, 2);
        }
#if defined(__linux__)
        ::syscall(SYS_close_range, 3U, ~0U, 0U); // nothing of the shim's leaks in
#endif
        ::execl(exe.c_str(), exe.c_str(), "daemon", "run", static_cast<char*>(nullptr));
        ::_exit(127);
    }
    int status = 0;
    while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        throw core::IoError("daemon::spawn_daemon",
                            "could not detach the daemon from '" + exe + "'",
                            "run with --no-daemon, and report the platform");
    }
#endif
}

} // namespace ulsp::daemon
