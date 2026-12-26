// Path queries (graph-lite/walk.h): bidirectional breadth-first search.
//
// One search grows from the start along the requested direction, the other
// from the target against it; each round expands the smaller frontier by one
// level. The first node both have seen is on a fewest-edge path, so the search
// ends there, in the middle of a level: before this round every node within a
// hops of the start and b of the target was seen and none by both, so no path
// has a + b edges or fewer; the one just closed has a + 1 + b.
//
// Admission is the walks' rule seen from both ends: an edge must pass the
// edge filter, and the node it leads to (in the requested direction) the node
// filter. The forward search checks the node it reaches; the backward search
// checks the node it leaves, except the start, which is always admitted.
#include "graph-lite.h"

#include "filter.hpp"
#include "store.hpp"
#include "visited.hpp"

#include <algorithm>
#include <optional>
#include <vector>

namespace {

using graph_lite::internal::CompiledFilter;
using graph_lite::internal::kNoIndex;
using graph_lite::internal::Store;
using graph_lite::internal::Visited;

template <typename Fn>
graph_lite_status guarded(Fn&& fn) {
    try {
        return fn();
    } catch (...) {
        return GRAPH_LITE_ERR_OUT_OF_MEMORY;
    }
}

struct Step {
    uint32_t node;
    uint32_t parent; // index into the same side's steps; kNoIndex at the root
};

// One side of the search: steps in discovery order, the current level's
// range, and node -> step index.
struct Side {
    Side(uint32_t slots, uint32_t root) : seen(slots, UINT64_MAX) {
        seen.insert(root, 0);
        steps.push_back({root, kNoIndex});
    }

    Visited seen;
    std::vector<Step> steps;
    size_t level_begin = 0;
    size_t level_end = 1;

    [[nodiscard]] size_t frontier() const noexcept { return level_end - level_begin; }
};

// The node both sides have seen: its step index on each.
struct Meet {
    uint32_t forward;
    uint32_t backward;
};

class PathSearch {
public:
    PathSearch(const Store& store, const CompiledFilter& filter, bool reverse, uint32_t origin,
               uint32_t goal)
        : store_(store), filter_(filter), reverse_(reverse), origin_(origin),
          forward_(store.node_slots(), origin), backward_(store.node_slots(), goal) {}

    // Node ids start..target, or empty when no admissible route exists.
    std::vector<graph_lite_id> run() {
        std::vector<graph_lite_id> path;
        std::optional<Meet> meet;
        while (!meet && forward_.frontier() > 0 && backward_.frontier() > 0)
            meet = expand(forward_.frontier() <= backward_.frontier());
        if (!meet)
            return path;
        for (uint32_t at = meet->forward; at != kNoIndex; at = forward_.steps[at].parent)
            path.push_back(store_.node_id_at(forward_.steps[at].node));
        std::reverse(path.begin(), path.end());
        for (uint32_t at = backward_.steps[meet->backward].parent; at != kNoIndex;
             at = backward_.steps[at].parent)
            path.push_back(store_.node_id_at(backward_.steps[at].node));
        return path;
    }

private:
    // Expands one level of one side, up to the first node the other has seen.
    std::optional<Meet> expand(bool forward) {
        Side& side = forward ? forward_ : backward_;
        const Side& other = forward ? backward_ : forward_;
        const bool out = forward != reverse_; // forward search follows the requested direction
        std::optional<Meet> meet;
        for (size_t i = side.level_begin; i < side.level_end && !meet; ++i) {
            const uint32_t from = side.steps[i].node;
            const auto visit = [&](uint32_t next, uint32_t edge) {
                if (!filter_.admits_edge(store_, edge))
                    return true;
                // The node the edge leads to in the requested direction: the
                // one reached going forward, the one left going backward.
                const uint32_t head = forward ? next : from;
                if (head != origin_ && !filter_.admits_node(store_, head))
                    return true;
                // Going backward, `next` heads the edge it will be left by.
                if (!forward && next != origin_ && !filter_.admits_node(store_, next))
                    return true;
                const auto index = static_cast<uint32_t>(side.steps.size());
                if (!side.seen.insert(next, index))
                    return true;
                side.steps.push_back({next, static_cast<uint32_t>(i)});
                const uint32_t there = other.seen.find(next);
                if (there == kNoIndex)
                    return true;
                meet = forward ? Meet{index, there} : Meet{there, index};
                return false;
            };
            if (out)
                store_.for_each_adjacent<true>(from, visit);
            else
                store_.for_each_adjacent<false>(from, visit);
        }
        side.level_begin = side.level_end;
        side.level_end = side.steps.size();
        return meet;
    }

    const Store& store_;
    const CompiledFilter& filter_;
    bool reverse_;
    uint32_t origin_;
    Side forward_;
    Side backward_;
};

bool valid_direction(graph_lite_walk_direction direction) {
    return direction == GRAPH_LITE_WALK_FORWARD || direction == GRAPH_LITE_WALK_REVERSE;
}

graph_lite_status deliver(const std::vector<graph_lite_id>& path, graph_lite_id* buffer,
                          uint64_t capacity, uint64_t* out_count) {
    if (path.empty()) {
        *out_count = 0;
        return GRAPH_LITE_ERR_NO_PATH;
    }
    *out_count = path.size();
    if (capacity < path.size())
        return GRAPH_LITE_ERR_BUFFER_TOO_SMALL;
    std::copy(path.begin(), path.end(), buffer);
    return GRAPH_LITE_OK;
}

// Everything a path query can answer before any filter is compiled or search
// state exists: a missing endpoint, the one-node path, and the O(1) dead ends
// — nothing leaves the origin, or nothing enters the goal, in the walked
// direction. Allocates nothing, so these answers never become OUT_OF_MEMORY.
template <typename Compile>
graph_lite_status find_path(const graph_lite_graph* graph, graph_lite_id start,
                            graph_lite_id target, graph_lite_walk_direction direction,
                            Compile compile, graph_lite_id* buffer, uint64_t capacity,
                            uint64_t* out_count) {
    const Store& store = graph->store;
    const uint32_t origin = store.node_dense(start);
    const uint32_t goal = store.node_dense(target);
    if (origin == kNoIndex || goal == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    if (origin == goal) {
        *out_count = 1;
        if (capacity < 1)
            return GRAPH_LITE_ERR_BUFFER_TOO_SMALL;
        buffer[0] = start;
        return GRAPH_LITE_OK;
    }
    const bool reverse = direction == GRAPH_LITE_WALK_REVERSE;
    if ((reverse ? store.degree<false>(origin) : store.degree<true>(origin)) == 0 ||
        (reverse ? store.degree<true>(goal) : store.degree<false>(goal)) == 0) {
        *out_count = 0;
        return GRAPH_LITE_ERR_NO_PATH;
    }
    const CompiledFilter filter = compile();
    std::vector<graph_lite_id> path;
    if (filter.admits_node(store, goal))
        path = PathSearch(store, filter, reverse, origin, goal).run();
    return deliver(path, buffer, capacity, out_count);
}

bool valid_arguments(const graph_lite_graph* graph, graph_lite_walk_direction direction,
                     const graph_lite_id* buffer, uint64_t capacity, const uint64_t* out_count) {
    return graph && out_count && valid_direction(direction) && (buffer || capacity == 0);
}

} // namespace

extern "C" {

graph_lite_status graph_lite_any_path(const graph_lite_graph* graph, graph_lite_id start,
                                      graph_lite_id target, graph_lite_walk_direction direction,
                                      int filter_node_tag, graph_lite_tag node_tag,
                                      int filter_edge_tag, graph_lite_tag edge_tag,
                                      graph_lite_id* buffer, uint64_t capacity,
                                      uint64_t* out_count) {
    // A shortest path is an admissible path; one search serves both.
    return graph_lite_shortest_path(graph, start, target, direction, filter_node_tag, node_tag,
                                    filter_edge_tag, edge_tag, buffer, capacity, out_count);
}

graph_lite_status graph_lite_shortest_path(const graph_lite_graph* graph, graph_lite_id start,
                                           graph_lite_id target,
                                           graph_lite_walk_direction direction, int filter_node_tag,
                                           graph_lite_tag node_tag, int filter_edge_tag,
                                           graph_lite_tag edge_tag, graph_lite_id* buffer,
                                           uint64_t capacity, uint64_t* out_count) {
    if (!valid_arguments(graph, direction, buffer, capacity, out_count))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded([&] {
        return find_path(
            graph, start, target, direction,
            [&] {
                return CompiledFilter(graph->store, filter_node_tag, node_tag, filter_edge_tag,
                                      edge_tag);
            },
            buffer, capacity, out_count);
    });
}

graph_lite_status graph_lite_shortest_path_filtered(const graph_lite_graph* graph,
                                                    graph_lite_id start, graph_lite_id target,
                                                    graph_lite_walk_direction direction,
                                                    const graph_lite_filter* filter,
                                                    graph_lite_id* buffer, uint64_t capacity,
                                                    uint64_t* out_count) {
    if (!valid_arguments(graph, direction, buffer, capacity, out_count))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded([&] {
        return find_path(
            graph, start, target, direction, [&] { return CompiledFilter(graph->store, filter); },
            buffer, capacity, out_count);
    });
}

} // extern "C"
