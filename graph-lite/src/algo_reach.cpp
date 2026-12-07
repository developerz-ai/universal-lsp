// graph_lite_k_hop_count: bounded reach per start.
//
// A bounded count walks the store directly, level by level, with a visited
// set from visited.hpp — no copy, so a few starts with small k stay cheap on
// a large graph. Unbounded reach on a large graph is a full BFS; there the
// admitted subgraph is copied once into CSR and each start runs a
// direction-optimizing BFS (Beamer, Asanović, Patterson, SC'12): top-down
// while the frontier is small, bottom-up — every unvisited node scans its
// parents for one in the frontier — once the frontier's edges outnumber a
// fraction of the unexplored ones. Bottom-up is what the materialized reverse
// adjacency buys: on a low-diameter graph the middle levels touch a fraction
// of the edges a top-down step would.
#include "graph-lite.h"

#include "algo_support.hpp"
#include "visited.hpp"

#include <vector>

namespace {

using namespace graph_lite::internal;

constexpr uint32_t kUnbounded = UINT32_MAX;
constexpr uint32_t kDirectionOptimizingFrom = 4096; // node slots
constexpr uint64_t kAlpha = 14; // to bottom-up: frontier edges > unexplored / alpha
constexpr uint64_t kBeta = 24;  // back to top-down: frontier nodes < n / beta

template <typename Fn>
void each_step(const Store& store, uint32_t node, bool reverse, Fn&& fn) {
    if (reverse)
        store.for_each_adjacent<false>(node, fn);
    else
        store.for_each_adjacent<true>(node, fn);
}

uint64_t bounded_reach(const Store& store, const CompiledFilter& filter, uint32_t origin,
                       uint32_t hops, bool reverse) {
    Visited seen(store.node_slots(), UINT64_MAX);
    seen.insert(origin);
    std::vector<uint32_t> frontier{origin};
    std::vector<uint32_t> next;
    uint64_t count = 0;
    for (uint32_t depth = 0; depth < hops && !frontier.empty(); ++depth) {
        for (const uint32_t u : frontier)
            each_step(store, u, reverse, [&](uint32_t w, uint32_t edge) {
                if (filter.admits_edge(store, edge) && !seen.contains(w) &&
                    filter.admits_node(store, w)) {
                    seen.insert(w);
                    next.push_back(w);
                }
            });
        count += next.size();
        frontier.swap(next);
        next.clear();
    }
    return count;
}

class Reach {
public:
    Reach(const Subgraph& graph, bool reverse)
        : graph_(graph), reverse_(reverse), visited_(graph.size(), 0) {}

    // Nodes reached from a first frontier of local nodes (already one hop
    // out), plus that frontier itself; `root` (kNoIndex if not admitted) is
    // marked but not counted.
    uint64_t count(uint32_t root, std::vector<uint32_t> frontier) {
        std::fill(visited_.begin(), visited_.end(), 0);
        if (root != kNoIndex)
            visited_[root] = 1;
        for (const uint32_t v : frontier)
            visited_[v] = 1;
        uint64_t reached = frontier.size();
        uint64_t unexplored = graph_.edge_count();
        bool bottom_up = false;
        std::vector<uint32_t> next;
        std::vector<uint8_t> in_frontier;
        while (!frontier.empty()) {
            uint64_t frontier_edges = 0;
            for (const uint32_t v : frontier)
                frontier_edges += children(v).size();
            if (!bottom_up && frontier_edges > unexplored / kAlpha)
                bottom_up = true;
            else if (bottom_up && frontier.size() < graph_.size() / kBeta)
                bottom_up = false;
            unexplored -= std::min(unexplored, frontier_edges);
            next.clear();
            if (bottom_up) {
                in_frontier.assign(graph_.size(), 0);
                for (const uint32_t v : frontier)
                    in_frontier[v] = 1;
                for (uint32_t v = 0; v < graph_.size(); ++v) {
                    if (visited_[v])
                        continue;
                    for (const uint32_t parent : parents(v))
                        if (in_frontier[parent]) {
                            visited_[v] = 1;
                            next.push_back(v);
                            break;
                        }
                }
            } else {
                for (const uint32_t v : frontier)
                    for (const uint32_t w : children(v))
                        if (!visited_[w]) {
                            visited_[w] = 1;
                            next.push_back(w);
                        }
            }
            reached += next.size();
            frontier.swap(next);
        }
        return reached;
    }

private:
    [[nodiscard]] std::span<const uint32_t> children(uint32_t v) const noexcept {
        return reverse_ ? graph_.in(v) : graph_.out(v);
    }

    [[nodiscard]] std::span<const uint32_t> parents(uint32_t v) const noexcept {
        return reverse_ ? graph_.out(v) : graph_.in(v);
    }

    const Subgraph& graph_;
    bool reverse_;
    std::vector<uint8_t> visited_;
};

// The admitted first hop from a start, which itself bypasses the filter.
std::vector<uint32_t> first_hop(const Store& store, const CompiledFilter& filter,
                                const Subgraph& graph, uint32_t origin, bool reverse) {
    std::vector<uint32_t> hop;
    std::vector<uint8_t> taken(graph.size(), 0);
    const uint32_t self = graph.local[origin];
    each_step(store, origin, reverse, [&](uint32_t w, uint32_t edge) {
        const uint32_t v = graph.local[w];
        if (v != kNoIndex && v != self && !taken[v] && filter.admits_edge(store, edge)) {
            taken[v] = 1;
            hop.push_back(v);
        }
    });
    return hop;
}

} // namespace

extern "C" {

graph_lite_status graph_lite_k_hop_count(const graph_lite_graph* graph,
                                         const graph_lite_filter* filter,
                                         graph_lite_walk_direction direction,
                                         const graph_lite_id* starts, uint64_t start_count,
                                         uint32_t max_hops, uint64_t* counts) {
    if (!graph || (direction != GRAPH_LITE_WALK_FORWARD && direction != GRAPH_LITE_WALK_REVERSE) ||
        (start_count > 0 && (!starts || !counts)))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded_algo([&] {
        const Store& store = graph->store;
        const bool reverse = direction == GRAPH_LITE_WALK_REVERSE;
        std::vector<uint32_t> origins(start_count);
        for (uint64_t i = 0; i < start_count; ++i) {
            origins[i] = store.node_dense(starts[i]);
            if (origins[i] == kNoIndex)
                return GRAPH_LITE_ERR_NOT_FOUND;
        }
        const CompiledFilter compiled(store, filter);
        std::vector<uint64_t> result(start_count);
        if (max_hops == kUnbounded && store.node_slots() >= kDirectionOptimizingFrom) {
            Subgraph sub = admitted_nodes(store, compiled);
            with_edges(store, compiled, sub);
            Reach reach(sub, reverse);
            for (uint64_t i = 0; i < start_count; ++i)
                result[i] = reach.count(sub.local[origins[i]],
                                        first_hop(store, compiled, sub, origins[i], reverse));
        } else {
            for (uint64_t i = 0; i < start_count; ++i)
                result[i] = bounded_reach(store, compiled, origins[i], max_hops, reverse);
        }
        std::copy(result.begin(), result.end(), counts);
        return GRAPH_LITE_OK;
    });
}

} // extern "C"
