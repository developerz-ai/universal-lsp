// Bytes the process asked operator new for, counted: what a test compares at
// two sizes when the work it bounds is memory, which a clock measures only
// through the time the allocator took. Linked into one suite, whose every
// operator new and delete are the ones in allocations.cpp.
#ifndef ULSP_TESTS_ANALYSIS_ALLOCATIONS_HPP
#define ULSP_TESTS_ANALYSIS_ALLOCATIONS_HPP

#include <cstdint>

namespace ulsp::analysis::test {

/// Bytes requested from operator new since the last reset, freed or not.
std::uint64_t allocated_bytes() noexcept;
void reset_allocated_bytes() noexcept;

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_ALLOCATIONS_HPP
