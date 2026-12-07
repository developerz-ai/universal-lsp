// graph-lite C++ ergonomics: the algorithms of graph-lite/algo.h as calls
// that size their own buffers. Included by graph-lite.hpp — include that, not
// this. Header-only, implemented entirely in terms of graph-lite.h.
#ifndef GRAPH_LITE_ALGORITHMS_HPP
#define GRAPH_LITE_ALGORITHMS_HPP

#ifndef GRAPH_LITE_HPP
#error "include graph-lite.hpp, not graph-lite/algorithms.hpp"
#endif

#include <cstdint>
#include <vector>

namespace graph_lite {

/// ids ascending, values[i] belonging to ids[i].
template <typename Value>
struct PerNode {
    std::vector<graph_lite_id> ids;
    std::vector<Value> values;
    uint64_t groups = 0; // components / communities; 0 for scores
};

namespace detail {

// The size query, then the sized call: the convention every binding uses.
template <typename Value, typename Call>
PerNode<Value> per_node(Call call) {
    PerNode<Value> out;
    uint64_t count = 0;
    const graph_lite_status probe = call(nullptr, nullptr, 0, &count, &out.groups);
    if (probe != GRAPH_LITE_ERR_BUFFER_TOO_SMALL)
        check(probe);
    out.ids.resize(count);
    out.values.resize(count);
    check(call(out.ids.data(), out.values.data(), count, &count, &out.groups));
    return out;
}

} // namespace detail

struct PageRankOptions {
    double damping = 0.85;
    uint32_t max_iterations = 20;
    double tolerance = 1e-6;
    std::vector<graph_lite_id> seeds; // empty: classic PageRank
    const Filter* filter = nullptr;
};

[[nodiscard]] inline PerNode<float> pagerank(const Graph& graph,
                                             const PageRankOptions& options = {}) {
    const graph_lite_filter* filter = options.filter ? options.filter->handle() : nullptr;
    return detail::per_node<float>([&](graph_lite_id* ids, float* scores, uint64_t capacity,
                                       uint64_t* count, uint64_t*) {
        return graph_lite_pagerank(graph.handle(), filter, options.damping, options.max_iterations,
                                   options.tolerance, options.seeds.data(), options.seeds.size(),
                                   ids, scores, capacity, count);
    });
}

/// Component of each node, named by its smallest node id.
[[nodiscard]] inline PerNode<graph_lite_id> strongly_connected(const Graph& graph,
                                                               const Filter* filter = nullptr) {
    return detail::per_node<graph_lite_id>([&](graph_lite_id* ids, graph_lite_id* labels,
                                               uint64_t capacity, uint64_t* count,
                                               uint64_t* groups) {
        return graph_lite_scc(graph.handle(), filter ? filter->handle() : nullptr, ids, labels,
                              capacity, count, groups);
    });
}

[[nodiscard]] inline PerNode<graph_lite_id> weakly_connected(const Graph& graph,
                                                             const Filter* filter = nullptr) {
    return detail::per_node<graph_lite_id>([&](graph_lite_id* ids, graph_lite_id* labels,
                                               uint64_t capacity, uint64_t* count,
                                               uint64_t* groups) {
        return graph_lite_wcc(graph.handle(), filter ? filter->handle() : nullptr, ids, labels,
                              capacity, count, groups);
    });
}

[[nodiscard]] inline PerNode<graph_lite_id> label_propagation(const Graph& graph,
                                                              uint32_t max_iterations = 20,
                                                              const Filter* filter = nullptr) {
    return detail::per_node<graph_lite_id>([&](graph_lite_id* ids, graph_lite_id* labels,
                                               uint64_t capacity, uint64_t* count,
                                               uint64_t* groups) {
        return graph_lite_label_propagation(graph.handle(), filter ? filter->handle() : nullptr,
                                            max_iterations, ids, labels, capacity, count, groups);
    });
}

/// Reach count per start within max_hops (UINT32_MAX: unbounded).
[[nodiscard]] inline std::vector<uint64_t>
k_hop_count(const Graph& graph, const std::vector<graph_lite_id>& starts, uint32_t max_hops,
            graph_lite_walk_direction direction = GRAPH_LITE_WALK_FORWARD,
            const Filter* filter = nullptr) {
    std::vector<uint64_t> counts(starts.size());
    check(graph_lite_k_hop_count(graph.handle(), filter ? filter->handle() : nullptr, direction,
                                 starts.data(), starts.size(), max_hops, counts.data()));
    return counts;
}

} // namespace graph_lite

#endif // GRAPH_LITE_ALGORITHMS_HPP
