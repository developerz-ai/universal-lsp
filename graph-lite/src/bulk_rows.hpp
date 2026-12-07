// Batch input for a bulk build, split from store.hpp so each stays one job.
#ifndef GRAPH_LITE_BULK_ROWS_HPP
#define GRAPH_LITE_BULK_ROWS_HPP

#include "graph-lite.h" // graph_lite_id

#include <cstdint>
#include <vector>

namespace graph_lite::internal {

// A bulk build's input (store_bulk.cpp): fresh entities from a batch, plus
// which of the store's current slots the batch removes. A fresh edge endpoint
// below kFreshRef is a dense node of the store; kFreshRef + k is fresh node k.
inline constexpr uint64_t kFreshRef = uint64_t{1} << 32;

struct BulkRows {
    std::vector<graph_lite_id> node_ids; // fresh, any order
    std::vector<uint64_t> node_tags;
    std::vector<uint8_t> node_alive; // 0: added, then removed by the batch
    std::vector<graph_lite_id> edge_ids;
    std::vector<uint64_t> edge_from; // endpoint refs, see kFreshRef
    std::vector<uint64_t> edge_to;
    std::vector<uint64_t> edge_tags;
    std::vector<uint8_t> edge_alive;
    std::vector<uint64_t> removed_nodes; // bitset over current node slots, may be empty
    std::vector<uint64_t> removed_edges; // likewise; an edge also dies with an endpoint
};

[[nodiscard]] inline bool bit_set(const std::vector<uint64_t>& bits, uint32_t at) noexcept {
    return at / 64 < bits.size() && ((bits[at / 64] >> (at % 64)) & 1U);
}

} // namespace graph_lite::internal

#endif // GRAPH_LITE_BULK_ROWS_HPP
