// The micro benches behind the instruction-count PR gate (plan 101 slice 23,
// docs/engine/performance.md §Gates): small fixed workloads over the engine's
// hot kernels, fixed seed, one thread, so the instructions and the heap
// allocations they execute are a deterministic function of the code.
//
// A kernel's `prepare` builds its input; `run` is the measured part —
// scripts/perf/micro.ts counts only the instructions under
// `micro_kernel_measured` (callgrind --toggle-collect) and the allocations the
// counting allocator sees while it runs.
#ifndef ULSP_TESTS_ENGINE_PERF_MICRO_KERNELS_HPP
#define ULSP_TESTS_ENGINE_PERF_MICRO_KERNELS_HPP

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string_view>

namespace ulsp::perf {

class Kernel {
public:
    Kernel() = default;
    virtual ~Kernel() = default;
    Kernel(const Kernel&) = delete;
    Kernel& operator=(const Kernel&) = delete;
    Kernel(Kernel&&) = delete;
    Kernel& operator=(Kernel&&) = delete;

    /// The measured work. Returns a checksum of what it computed, so the
    /// optimiser cannot drop it and a changed answer shows as a changed sum.
    virtual std::uint64_t run() = 0;
};

struct KernelSpec {
    std::string_view name;
    std::string_view what;
    /// Builds the kernel's input; not measured. `divisor` shrinks it: 1 for
    /// the gate's counts, more for a debug-build test of determinism.
    std::function<std::unique_ptr<Kernel>(std::uint32_t divisor)> prepare;
};

/// Every kernel, in a fixed order.
std::span<const KernelSpec> kernels();

/// The kernel named `name`; throws ConfigError naming the known ones.
const KernelSpec& kernel(std::string_view name);

} // namespace ulsp::perf

#endif // ULSP_TESTS_ENGINE_PERF_MICRO_KERNELS_HPP
