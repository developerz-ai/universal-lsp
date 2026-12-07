// Native graph traversal at the C ABI seam. The result snapshot owns only ids,
// so it is readable after its source graph changes or is destroyed. Path
// queries live in paths.cpp.
#include "graph-lite.h"

#include "filter.hpp"
#include "store.hpp"
#include "visited.hpp"

#include <algorithm>
#include <memory>
#include <vector>

struct graph_lite_traversal {
    std::vector<graph_lite_id> ids;
    size_t position = 0;
    bool partial = false;
};

namespace {

using graph_lite::internal::CompiledFilter;
using graph_lite::internal::kNoIndex;
using graph_lite::internal::Store;
using graph_lite::internal::Visited;

bool valid_order(graph_lite_walk_order order) {
    return order == GRAPH_LITE_WALK_BREADTH_FIRST || order == GRAPH_LITE_WALK_DEPTH_FIRST;
}

bool valid_direction(graph_lite_walk_direction direction) {
    return direction == GRAPH_LITE_WALK_FORWARD || direction == GRAPH_LITE_WALK_REVERSE;
}

template <typename Fn>
graph_lite_status guarded(Fn&& fn) {
    try {
        return fn();
    } catch (...) {
        return GRAPH_LITE_ERR_OUT_OF_MEMORY;
    }
}

// Visit the live edges of node in ascending edge-id order — the order every
// walk below is defined by (docs/graph-lite/traversal.md).
template <typename Fn>
void for_each_step(const Store& store, uint32_t node, bool reverse, Fn&& fn) {
    if (reverse)
        store.for_each_adjacent<false>(node, fn);
    else
        store.for_each_adjacent<true>(node, fn);
}

struct Work {
    uint32_t node;
    uint64_t depth;
};

graph_lite_status build_walk(const graph_lite_graph& graph, graph_lite_id start,
                             graph_lite_walk_order order, graph_lite_walk_direction direction,
                             const CompiledFilter& filter, uint64_t max_depth, uint64_t max_results,
                             graph_lite_traversal& traversal) {
    const Store& store = graph.store;
    const uint32_t origin = store.node_dense(start);
    if (origin == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;

    if (max_results == 0) { // nothing may be admitted: answer before allocating
        traversal.partial = true;
        return GRAPH_LITE_OK;
    }
    const bool reverse = direction == GRAPH_LITE_WALK_REVERSE;
    if ((reverse ? store.degree<false>(origin) : store.degree<true>(origin)) == 0) {
        traversal.ids.push_back(start); // a dead end: the walk is the origin alone
        return GRAPH_LITE_OK;
    }

    // A result limit bounds the reach, and with it the visited set's size.
    const uint64_t expected =
        max_results >= store.node_slots()
            ? UINT64_MAX
            : (max_results + 1) * (1 + store.edge_count() / (store.node_count() + 1));
    Visited discovered(store.node_slots(), expected);
    Visited depth_blocked(store.node_slots(), expected);
    std::vector<uint32_t> blocked;
    std::vector<Work> work;
    discovered.insert(origin);
    work.push_back({origin, 0});
    uint64_t admitted = 1;

    size_t next = 0;
    while (order == GRAPH_LITE_WALK_BREADTH_FIRST ? next < work.size() : !work.empty()) {
        Work current{};
        if (order == GRAPH_LITE_WALK_BREADTH_FIRST) {
            current = work[next++];
        } else {
            current = work.back();
            work.pop_back();
        }
        traversal.ids.push_back(store.node_id_at(current.node));

        for_each_step(store, current.node, reverse, [&](uint32_t candidate, uint32_t edge) {
            if (!filter.admits_edge(store, edge) || discovered.contains(candidate) ||
                !filter.admits_node(store, candidate))
                return;
            if (current.depth >= max_depth) {
                if (!depth_blocked.contains(candidate)) {
                    depth_blocked.insert(candidate);
                    blocked.push_back(candidate);
                }
                return;
            }
            if (admitted >= max_results) {
                traversal.partial = true;
                return;
            }
            discovered.insert(candidate);
            ++admitted;
            work.push_back({candidate, current.depth + 1});
        });
    }
    for (const uint32_t candidate : blocked)
        if (!discovered.contains(candidate))
            traversal.partial = true;
    return GRAPH_LITE_OK;
}

} // namespace

extern "C" {

graph_lite_status graph_lite_traversal_open(const graph_lite_graph* graph, graph_lite_id start,
                                            graph_lite_walk_order order,
                                            graph_lite_walk_direction direction,
                                            int filter_node_tag, graph_lite_tag node_tag,
                                            int filter_edge_tag, graph_lite_tag edge_tag,
                                            uint64_t max_depth, uint64_t max_results,
                                            graph_lite_traversal** out) {
    if (!graph || !out || !valid_order(order) || !valid_direction(direction))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded([&] {
        auto traversal = std::make_unique<graph_lite_traversal>();
        const CompiledFilter filter(graph->store, filter_node_tag, node_tag, filter_edge_tag,
                                    edge_tag);
        const graph_lite_status status =
            build_walk(*graph, start, order, direction, filter, max_depth, max_results, *traversal);
        if (status != GRAPH_LITE_OK)
            return status;
        *out = traversal.release();
        return GRAPH_LITE_OK;
    });
}

graph_lite_status
graph_lite_traversal_open_filtered(const graph_lite_graph* graph, graph_lite_id start,
                                   graph_lite_walk_order order, graph_lite_walk_direction direction,
                                   const graph_lite_filter* filter, uint64_t max_depth,
                                   uint64_t max_results, graph_lite_traversal** out) {
    if (!graph || !out || !valid_order(order) || !valid_direction(direction))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded([&] {
        auto traversal = std::make_unique<graph_lite_traversal>();
        const CompiledFilter compiled(graph->store, filter);
        const graph_lite_status status = build_walk(*graph, start, order, direction, compiled,
                                                    max_depth, max_results, *traversal);
        if (status != GRAPH_LITE_OK)
            return status;
        *out = traversal.release();
        return GRAPH_LITE_OK;
    });
}

graph_lite_status graph_lite_traversal_next(graph_lite_traversal* traversal,
                                            graph_lite_id* out_id) {
    if (!traversal || !out_id)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    if (traversal->position >= traversal->ids.size())
        return GRAPH_LITE_ERR_END;
    *out_id = traversal->ids[traversal->position++];
    return GRAPH_LITE_OK;
}

graph_lite_status graph_lite_traversal_partial(const graph_lite_traversal* traversal,
                                               int* out_partial) {
    if (!traversal || !out_partial)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    *out_partial = traversal->partial ? 1 : 0;
    return GRAPH_LITE_OK;
}

void graph_lite_traversal_destroy(graph_lite_traversal* traversal) {
    delete traversal;
}

} // extern "C"
