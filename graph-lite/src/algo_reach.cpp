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

    // Distinct admitted nodes reached from `origin` (a dense slot; it bypasses
    // the filter, as a walk's start does), the origin itself not counted. The
    // visited marks are cleared through `touched_`, so an isolated start costs
    // its own edges, not the graph's size.
    uint64_t count(const Store& store, const CompiledFilter& filter, uint32_t origin) {
        touched_.clear();
        const uint32_t root = graph_.local[origin];
        if (root != kNoIndex)
            mark(root);
        std::vector<uint32_t> frontier;
        each_step(store, origin, reverse_, [&](uint32_t w, uint32_t edge) {
            const uint32_t v = graph_.local[w];
            if (v != kNoIndex && !visited_[v] && filter.admits_edge(store, edge)) {
                mark(v);
                frontier.push_back(v);
            }
        });
        const uint64_t reached = frontier.empty() ? 0 : spread(std::move(frontier));
        for (const uint32_t v : touched_)
            visited_[v] = 0;
        return reached;
    }

private:
    void mark(uint32_t v) {
        visited_[v] = 1;
        touched_.push_back(v);
    }

    // The direction-optimizing BFS from a nonempty first frontier; returns the
    // frontier plus everything reached from it.
    uint64_t spread(std::vector<uint32_t> frontier) {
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
            if (bottom_up) { // a full scan either way: the per-level table is in budget
                in_frontier.assign(graph_.size(), 0);
                for (const uint32_t v : frontier)
                    in_frontier[v] = 1;
                for (uint32_t v = 0; v < graph_.size(); ++v) {
                    if (visited_[v])
                        continue;
                    for (const uint32_t parent : parents(v))
                        if (in_frontier[parent]) {
                            mark(v);
                            next.push_back(v);
                            break;
                        }
                }
            } else {
                for (const uint32_t v : frontier)
                    for (const uint32_t w : children(v))
                        if (!visited_[w]) {
                            mark(w);
                            next.push_back(w);
                        }
            }
            reached += next.size();
            frontier.swap(next);
        }
        return reached;
    }

    [[nodiscard]] std::span<const uint32_t> children(uint32_t v) const noexcept {
        return reverse_ ? graph_.in(v) : graph_.out(v);
    }

    [[nodiscard]] std::span<const uint32_t> parents(uint32_t v) const noexcept {
        return reverse_ ? graph_.out(v) : graph_.in(v);
    }

    const Subgraph& graph_;
    bool reverse_;
    std::vector<uint8_t> visited_;
    std::vector<uint32_t> touched_; // every node visited_ marks, for the reset
};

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
    if (start_count == 0)
        return GRAPH_LITE_OK; // nothing asked, nothing to build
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
            with_out_edges(store, compiled, sub);
            with_in_edges(store, compiled, sub);
            Reach reach(sub, reverse);
            for (uint64_t i = 0; i < start_count; ++i)
                result[i] = reach.count(store, compiled, origins[i]);
        } else {
            for (uint64_t i = 0; i < start_count; ++i)
                result[i] = bounded_reach(store, compiled, origins[i], max_hops, reverse);
        }
        std::copy(result.begin(), result.end(), counts);
        return GRAPH_LITE_OK;
    });
}

} // extern "C"
