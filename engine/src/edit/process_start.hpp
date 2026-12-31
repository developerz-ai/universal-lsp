// Which process it is that has a number. The system gives each number out again: the first process
// of a container has the same one at every start, and what a killed one left would be in the hands
// of a process that never heard of it. Two containers have it at the same time.
#ifndef ULSP_ENGINE_SRC_EDIT_PROCESS_START_HPP
#define ULSP_ENGINE_SRC_EDIT_PROCESS_START_HPP

#include <string>

#if defined(_WIN32)
#include "engine/core/handles.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#else
#include <signal.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#endif

#if defined(__linux__)
#include "engine/core/path_encoding.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <system_error>
#elif defined(__APPLE__)
#include <sys/sysctl.h>

#include <array>
#include <cstddef>
#endif

namespace ulsp::edit::detail {

inline long own_process() {
#if defined(_WIN32)
    return static_cast<long>(::GetCurrentProcessId());
#else
    return ::getpid();
#endif
}

/// The PID namespace of this process: in another one its number is that of another process, or of
/// none. Empty: the system has none, or does not say.
inline std::string own_pid_space() {
#if defined(__linux__)
    std::error_code ignored; // no /proc
    return core::path_to_utf8(std::filesystem::read_symlink("/proc/self/ns/pid", ignored));
#else
    return {};
#endif
}

/// Whether some process has the number.
inline bool runs(long process) {
#if defined(_WIN32)
    const auto held =
        core::own_handle(::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(process)));
    return held ? ::WaitForSingleObject(held.get(), 0) == WAIT_TIMEOUT
                : ::GetLastError() == ERROR_ACCESS_DENIED;
#else
    return ::kill(static_cast<pid_t>(process), 0) == 0 || errno == EPERM;
#endif
}

/// When the process with the number was started, in the system's own words, which no other one with
/// that number has. Empty: there is none, or the system does not say.
inline std::string start_of(long process) {
#if defined(_WIN32)
    const auto held = core::own_handle(
        ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(process)));
    FILETIME made{};
    FILETIME ended{};
    FILETIME in_kernel{};
    FILETIME in_user{};
    if (!held || ::GetProcessTimes(held.get(), &made, &ended, &in_kernel, &in_user) == 0) {
        return {};
    }
    return std::to_string((std::uint64_t{made.dwHighDateTime} << 32U) | made.dwLowDateTime);
#elif defined(__linux__)
    const auto text_of = [](const std::string& path) { // of no size before it is read
        std::ifstream in(path, std::ios::binary);
        std::array<char, 1024> part{};
        std::string text;
        do {
            in.read(part.data(), static_cast<std::streamsize>(part.size()));
            text.append(part.data(), static_cast<std::size_t>(in.gcount()));
        } while (in);
        return text;
    };
    // `7 (a name) S 1 7 ...`, and a name has any sign in it. The 22nd field is the time since the
    // machine was started, so which start that was belongs to it.
    const auto fields = text_of("/proc/" + std::to_string(process) + "/stat");
    auto at = fields.rfind(')');
    constexpr int from_the_name = 20;
    for (int i = 0; i < from_the_name && at != std::string::npos; ++i) {
        at = fields.find(' ', at + 1);
    }
    if (at == std::string::npos) {
        return {};
    }
    static const std::string machine = text_of("/proc/sys/kernel/random/boot_id");
    return fields.substr(at + 1, fields.find(' ', at + 1) - at) + machine;
#elif defined(__APPLE__)
    std::array<int, 4> asked{CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(process)};
    kinfo_proc info{};
    std::size_t size = sizeof(info);
    if (::sysctl(asked.data(), static_cast<unsigned>(asked.size()), &info, &size, nullptr, 0) !=
            0 ||
        size == 0) {
        return {};
    }
    const auto& start = info.kp_proc.p_starttime;
    return std::to_string(start.tv_sec) + "." + std::to_string(start.tv_usec);
#else
    static_cast<void>(process);
    return {};
#endif
}

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_PROCESS_START_HPP
