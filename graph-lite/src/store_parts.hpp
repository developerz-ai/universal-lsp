// What a store is rebuilt from and bounded by, split from store.hpp so each
// stays one job: the slot and id limits, and everything a compaction or a bulk
// build prepares aside before the store adopts it.
#ifndef GRAPH_LITE_STORE_PARTS_HPP
#define GRAPH_LITE_STORE_PARTS_HPP

#include "base_segment.hpp"
#include "id_rank.hpp"
#include "intern.hpp"

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

namespace graph_lite::internal {

// A dense index space ran out: more than kMaxSlots nodes or edges between two
// compactions. Maps to OUT_OF_MEMORY at the C seam, like any refusal to grow.
class CapacityError : public std::length_error {
public:
    using std::length_error::length_error;
};

// Dense indices are u32 with kNoIndex reserved. The internal test build may
// lower the limit: reaching the real one takes billions of entities.
#ifdef GRAPH_LITE_TEST_SLOT_LIMIT
inline uint32_t kMaxSlots = kNoIndex - 1;
#else
inline constexpr uint32_t kMaxSlots = kNoIndex - 1;
#endif

// An id counter that reaches this value is spent: the value itself is never
// issued, so the counter saturates instead of wrapping to the invalid id 0, and
// a saved counter always stays above every id it issued. An add on a spent
// counter is OUT_OF_MEMORY, like an exhausted slot space.
inline constexpr uint64_t kSpentId = UINT64_MAX;

// Everything a compaction builds before it commits; adopt() moves it in.
struct Compaction {
    std::shared_ptr<const BaseSegment> base;
    TagTable node_tags;
    TagTable edge_tags;
    IdRank node_rank;
    IdRank edge_rank;
    LiveBits node_live;
    LiveBits edge_live;
    std::vector<uint32_t> node_remap; // old dense -> new dense, kNoIndex if dead
    std::vector<uint32_t> edge_remap;
};

// The base of an empty store, shared by every one of them: a fresh Store
// allocates nothing.
[[nodiscard]] const std::shared_ptr<const BaseSegment>& empty_base() noexcept;

struct BulkBuild {
    Compaction next;                  // remaps cover the current slots
    std::vector<uint32_t> fresh_node; // fresh node k -> new dense, kNoIndex if dead
    std::vector<uint32_t> fresh_edge; // likewise; empty when fresh edge k is new dense k
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_STORE_PARTS_HPP
