// Batch input for a bulk build, split from store.hpp so each stays one job.
#ifndef GRAPH_LITE_BULK_ROWS_HPP
#define GRAPH_LITE_BULK_ROWS_HPP

#include "graph-lite.h" // graph_lite_id

#include <cstdint>
#include <vector>

namespace graph_lite::internal {

// A bulk build's input (store_bulk.cpp): fresh entities from a batch, plus
// which of the store's current slots the batch removes. An endpoint is a dense
// node of the store or the k-th fresh node; which, is a bit of the edge's state
// byte, so the two index spaces may overlap: a batch that removes as much as it
// adds is limited by what survives. On an empty store fresh node k already is
// node k of the new base, so the arrays move there without being rewritten.
inline constexpr uint8_t kAlive = 1; // clear: added, then removed by the batch
inline constexpr uint8_t kFromFresh = 2;
inline constexpr uint8_t kToFresh = 4;

struct BulkRows {
    std::vector<graph_lite_id> node_ids; // fresh, any order
    std::vector<uint64_t> node_tags;
    std::vector<uint8_t> node_state; // kAlive
    std::vector<graph_lite_id> edge_ids;
    std::vector<uint32_t> edge_from; // see above
    std::vector<uint32_t> edge_to;
    std::vector<uint64_t> edge_tags;
    std::vector<uint8_t> edge_state;     // kAlive, kFromFresh, kToFresh
    std::vector<uint64_t> removed_nodes; // bitset over current node slots, may be empty
    std::vector<uint64_t> removed_edges; // likewise; an edge also dies with an endpoint
};

[[nodiscard]] inline bool bit_set(const std::vector<uint64_t>& bits, uint32_t at) noexcept {
    return at / 64 < bits.size() && ((bits[at / 64] >> (at % 64)) & 1U);
}

} // namespace graph_lite::internal

#endif // GRAPH_LITE_BULK_ROWS_HPP
