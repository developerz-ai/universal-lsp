#pragma once
// How often a thread stopped to wait: for a lock somebody holds, a condition, a read the disk had
// to answer. What a latency test is about, without its clock: a machine with too much to do takes
// the core from a thread, which is not counted; the code under test made it wait, which is.

#include <cstdint>
#include <optional>

namespace ulsp::test {

/// Of the calling thread, since it began (its voluntary context switches). nullopt where the
/// system does not say, which is everywhere but Linux.
std::optional<std::uint64_t> thread_waits() noexcept;

} // namespace ulsp::test
