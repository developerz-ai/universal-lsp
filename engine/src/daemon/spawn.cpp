// The product's one process spawn (ADR 0013), pinned by path in
// scripts/lint/no-subprocess-allowlist.ts: the shim starting the shared
// daemon. It runs this same binary (`<self> daemon run`), never another tool.
#include "daemon/spawn.hpp"

#include "engine/core/error.hpp"

#include <cerrno>
#include <string>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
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

std::int64_t process_id() noexcept {
#if defined(_WIN32)
    return ::GetCurrentProcessId();
#else
    return ::getpid();
#endif
}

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
#elif defined(_WIN32)
    std::wstring path(256, L'\0');
    for (;;) {
        const DWORD length =
            ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            const auto error = std::system_category().message(static_cast<int>(::GetLastError()));
            throw core::IoError("daemon::self_executable", "GetModuleFileNameW: " + error,
                                "run with --no-daemon");
        }
        if (length < path.size()) {
            path.resize(length);
            return fs::path(path);
        }
        path.resize(path.size() * 2);
    }
#else
    throw core::ConfigError("daemon::self_executable", "the shared daemon is not supported here",
                            "run with --no-daemon");
#endif
}

void spawn_daemon(const fs::path& executable) {
#if defined(_WIN32)
    std::wstring command = L"\"" + executable.native() + L"\" daemon run";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (::CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                         DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &startup,
                         &child) == 0) {
        const auto error = std::system_category().message(static_cast<int>(::GetLastError()));
        throw core::IoError("daemon::spawn_daemon",
                            "cannot start '" + executable.string() + "': " + error,
                            "run with --no-daemon");
    }
    ::CloseHandle(child.hThread);
    ::CloseHandle(child.hProcess);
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
