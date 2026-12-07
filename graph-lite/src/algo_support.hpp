// The shared seam of graph-lite/algo.h: argument checks, the exception
// barrier, and the per-node output convention (ids ascending, size query,
// BUFFER_TOO_SMALL before any work).
#ifndef GRAPH_LITE_ALGO_SUPPORT_HPP
#define GRAPH_LITE_ALGO_SUPPORT_HPP

#include "graph-lite.h"

#include "subgraph.hpp"

#include <algorithm>
#include <cstdint>

namespace graph_lite::internal {

template <typename Fn>
graph_lite_status guarded_algo(Fn&& fn) {
    try {
        return fn();
    } catch (...) {
        return GRAPH_LITE_ERR_OUT_OF_MEMORY;
    }
}

// The checks that need no graph walk.
[[nodiscard]] inline bool valid_output(const graph_lite_graph* graph, const void* ids,
                                       const void* values, uint64_t capacity,
                                       const uint64_t* out_count) noexcept {
    return graph && out_count && ((ids && values) || capacity == 0);
}

// Sets *out_count; OK means "compute and write", anything else is the answer.
[[nodiscard]] inline graph_lite_status sized(const Subgraph& graph, uint64_t capacity,
                                             uint64_t* out_count) noexcept {
    *out_count = graph.size();
    return capacity < graph.size() ? GRAPH_LITE_ERR_BUFFER_TOO_SMALL : GRAPH_LITE_OK;
}

inline void write_ids(const Subgraph& graph, graph_lite_id* ids) noexcept {
    std::copy(graph.ids.begin(), graph.ids.end(), ids);
}

} // namespace graph_lite::internal

#endif // GRAPH_LITE_ALGO_SUPPORT_HPP
