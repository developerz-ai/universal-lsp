// The shim starting the shared daemon (ADR 0013) and, once a day, the update it is due
// (ADR 0033): pinned by path in scripts/lint/no-subprocess-allowlist.ts, the one place a
// serving ulsp starts a process. It runs this same binary, never another tool.
#include "daemon/spawn.hpp"

#include "engine/core/error.hpp"

#include <cerrno>
#include <string>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
#include "daemon/socket.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <vector>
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

#if defined(_WIN32)
namespace {

[[noreturn]] void spawn_failure(std::string_view operation, DWORD code) {
    throw core::IoError("daemon::spawn_detached",
                        std::string(operation) + ": " +
                            std::system_category().message(static_cast<int>(code)),
                        "run with --no-daemon, or report the Windows version");
}

} // namespace
#endif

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
    // An update has put another file in its place: that is the ulsp to start by now.
    constexpr std::string_view replaced = " (deleted)";
    if (const std::string name = exe.string(); name.ends_with(replaced) && !fs::exists(exe, ec)) {
        exe = name.substr(0, name.size() - replaced.size());
        if (!fs::exists(exe, ec)) {
            return "/proc/self/exe"; // none is there: what runs can still be started from here
        }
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
    std::error_code ec;
    const fs::path exe = fs::canonical(path.c_str(), ec);
    if (ec) { // an update or an uninstall took it away, and nothing is in its place
        throw core::IoError("daemon::self_executable",
                            "cannot resolve '" + std::string(path.c_str()) + "': " + ec.message(),
                            "install ulsp again, or run with --no-daemon");
    }
    return exe;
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

void spawn_detached(const fs::path& executable, const Errand& errand) {
#if defined(_WIN32)
    // The child validates all three stdio streams before entering daemon
    // mode. Give it NUL without inheriting the shim's client pipe handles.
    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE null =
        ::CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (null == INVALID_HANDLE_VALUE) {
        spawn_failure("cannot open NUL", ::GetLastError());
    }
    const OwnedHandle owned_null(null);
    SIZE_T bytes = 0;
    (void)::InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<std::byte> storage(bytes);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (::InitializeProcThreadAttributeList(attributes, 1, 0, &bytes) == 0) {
        spawn_failure("InitializeProcThreadAttributeList", ::GetLastError());
    }
    const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                          decltype(&::DeleteProcThreadAttributeList)>
        owned_attributes(attributes, ::DeleteProcThreadAttributeList);
    if (::UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &null,
                                    sizeof(null), nullptr, nullptr) == 0) {
        spawn_failure("UpdateProcThreadAttribute for NUL", ::GetLastError());
    }
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = null;
    startup.StartupInfo.hStdOutput = null;
    startup.StartupInfo.hStdError = null;
    startup.lpAttributeList = attributes;

    std::wstring command = L"\"" + executable.native() + L"\"";
    for (const char* word : errand) {
        if (word != nullptr) {
            command += L' ';
            command.append(word, word + std::char_traits<char>::length(word)); // ASCII
        }
    }
    // The detached server outlives the shim and must not hold its disposable
    // workspace as the process working directory.
    std::array<wchar_t, MAX_PATH> system_dir{};
    const auto count =
        ::GetSystemDirectoryW(system_dir.data(), static_cast<UINT>(system_dir.size()));
    if (count == 0 || count >= system_dir.size()) {
        spawn_failure("GetSystemDirectoryW",
                      count == 0 ? ::GetLastError() : ERROR_INSUFFICIENT_BUFFER);
    }
    PROCESS_INFORMATION child{};
    if (::CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                         DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | EXTENDED_STARTUPINFO_PRESENT,
                         nullptr, system_dir.data(), &startup.StartupInfo, &child) == 0) {
        const DWORD code = ::GetLastError();
        spawn_failure("cannot start '" + executable.string() + "'", code);
    }
    const OwnedHandle thread(child.hThread);
    const OwnedHandle process(child.hProcess);
#else
    // Everything the children need is built before fork: after it, only
    // async-signal-safe calls (the parent may have other threads).
    const std::string exe = executable.string();
    const pid_t child = ::fork();
    if (child < 0) {
        throw core::IoError("daemon::spawn_detached",
                            "fork failed: " + std::system_category().message(errno),
                            "raise the process limit, or run with --no-daemon");
    }
    if (child == 0) {
        ::setsid(); // no controlling terminal: the shim's session ending must not end it
        const pid_t detached = ::fork();
        if (detached != 0) {
            ::_exit(detached < 0 ? 1 : 0); // it is re-parented; nobody waits on it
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
        ::execl(exe.c_str(), exe.c_str(), errand[0], errand[1], static_cast<char*>(nullptr));
        ::_exit(127);
    }
    int status = 0;
    while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        throw core::IoError("daemon::spawn_detached", "could not detach another '" + exe + "'",
                            "run with --no-daemon, and report the platform");
    }
#endif
}

} // namespace ulsp::daemon
