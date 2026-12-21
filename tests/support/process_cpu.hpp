#pragma once
// The processor time this process has run, user and system, in seconds: what a CPU-ratio
// test compares. Not std::clock(), which is wall time on Windows, where a scheduling pause
// would then count as work. Load on the machine is not counted on any platform.

#include <stdexcept>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <time.h> // clock_gettime: POSIX, not in <ctime>

#include <cerrno>
#endif

namespace ulsp::test {

/// The platform refused to say how much processor time the process has used.
class ProcessCpuError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

inline double process_cpu_seconds() {
#if defined(_WIN32)
    FILETIME creation{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user) == 0) {
        throw ProcessCpuError("GetProcessTimes failed: error " + std::to_string(GetLastError()));
    }
    const auto ticks = [](const FILETIME& f) {
        return (static_cast<unsigned long long>(f.dwHighDateTime) << 32U) | f.dwLowDateTime;
    };
    return static_cast<double>(ticks(kernel) + ticks(user)) / 1e7; // 100 ns ticks
#else
    timespec now{};
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now) != 0) {
        throw ProcessCpuError("clock_gettime(CLOCK_PROCESS_CPUTIME_ID) failed: errno " +
                              std::to_string(errno));
    }
    return static_cast<double>(now.tv_sec) + static_cast<double>(now.tv_nsec) / 1e9;
#endif
}

} // namespace ulsp::test
