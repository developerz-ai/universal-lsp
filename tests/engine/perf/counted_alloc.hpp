// Heap allocations counted by replacing the global allocator in the binary
// that links counted_alloc.cpp (the micro bench and its test) — the memory
// test's pattern (tests/engine/index/memory_test.cpp).
#ifndef ULSP_TESTS_ENGINE_PERF_COUNTED_ALLOC_HPP
#define ULSP_TESTS_ENGINE_PERF_COUNTED_ALLOC_HPP

#include <cstdint>

namespace ulsp::perf {

struct Allocations {
    std::uint64_t calls = 0;
    std::uint64_t bytes = 0;

    friend bool operator==(const Allocations&, const Allocations&) = default;
};

/// Totals since the process started, every thread.
Allocations allocations_so_far() noexcept;

template <class F>
Allocations count_allocations(F&& fn) {
    const Allocations before = allocations_so_far();
    fn();
    const Allocations after = allocations_so_far();
    return {after.calls - before.calls, after.bytes - before.bytes};
}

} // namespace ulsp::perf

#endif // ULSP_TESTS_ENGINE_PERF_COUNTED_ALLOC_HPP
