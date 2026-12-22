#pragma once
// The processor time this process has run, user and system, in seconds: what a CPU-ratio
// test compares. Not std::clock(), which is wall time on Windows, where a scheduling pause
// would then count as work. Load on the machine is not counted on any platform.
//
// Defined in process_cpu.cpp: <windows.h> defines `interface` and `small` as macros, and
// must reach no suite that includes this.

#include <stdexcept>
#include <utility>

namespace ulsp::test {

/// The platform refused to say how much processor time the process has used.
class ProcessCpuError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Throws ProcessCpuError when the platform cannot say.
double process_cpu_seconds();

/// Processor seconds one call of `run` costs, averaged over as many calls as fill
/// `at_least` seconds. A ratio test compares two of these: Windows counts processor time in
/// 15.6 ms ticks, so a single cheap call reads 0 there and any ratio over it is noise.
template <class Run>
double cpu_seconds_per_call(Run&& run, double at_least = 0.2) {
    int calls = 0;
    const double start = process_cpu_seconds();
    double spent = 0;
    do {
        std::forward<Run>(run)();
        ++calls;
        spent = process_cpu_seconds() - start;
    } while (spent < at_least);
    return spent / calls;
}

} // namespace ulsp::test
