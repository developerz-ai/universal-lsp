#pragma once
// The processor time this process has run, user and system, in seconds: what a CPU-ratio
// test compares. Not std::clock(), which is wall time on Windows, where a scheduling pause
// would then count as work. Load on the machine is not counted on any platform.
//
// Defined in process_cpu.cpp: <windows.h> defines `interface` and `small` as macros, and
// must reach no suite that includes this.

#include <stdexcept>

namespace ulsp::test {

/// The platform refused to say how much processor time the process has used.
class ProcessCpuError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Throws ProcessCpuError when the platform cannot say.
double process_cpu_seconds();

} // namespace ulsp::test
