#include "process_cpu.hpp"

#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>

#include <cerrno>
#endif

namespace ulsp::test {

double process_cpu_seconds() {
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
    rusage self{};
    if (::getrusage(RUSAGE_SELF, &self) != 0) {
        throw ProcessCpuError("getrusage(RUSAGE_SELF) failed: errno " + std::to_string(errno));
    }
    const auto seconds = [](const timeval& t) {
        return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_usec) / 1e6;
    };
    return seconds(self.ru_utime) + seconds(self.ru_stime);
#endif
}

} // namespace ulsp::test
