// Bytes freed on another thread than the one that allocated them, until that one's
// allocator is asked to collect: what mimalloc, the release binary's allocator, keeps
// resident for a thread that sleeps (engine/core/heap.hpp). Counted by replacing the
// global allocator and `mi_collect` in the binary that links heap_owners.cpp, so a test
// sees what no other build of the engine shows, in bytes and not as RSS.
#ifndef ULSP_TESTS_ENGINE_PERF_HEAP_OWNERS_HPP
#define ULSP_TESTS_ENGINE_PERF_HEAP_OWNERS_HPP

#include <cstdint>

namespace ulsp::perf {

/// Held now for every living thread but the calling one.
std::int64_t uncollected_bytes() noexcept;

} // namespace ulsp::perf

#endif // ULSP_TESTS_ENGINE_PERF_HEAP_OWNERS_HPP
