// Native graph traversal at the C ABI seam. The result snapshot owns only ids,
// so it is readable after its source graph changes or is destroyed.
#include "graph-lite.h"

#include "store.hpp"

#include <algorithm>
#include <memory>
#include <vector>

struct graph_lite_traversal {
    std::vector<graph_lite_id> ids;
    size_t position = 0;
    bool partial = false;
};

namespace {

using graph_lite::internal::kNoIndex;
using graph_lite::internal::Store;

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

// One bit per dense node slot, in 4096-bit pages allocated as the walk first
// reaches them: a walk that touches k nodes allocates at most k pages and a
// directory of one pointer per 4096 slots, never a graph-sized bitmap.
class NodeSet {
public:
    explicit NodeSet(uint32_t slots) : slots_(slots) {}

    bool contains(uint32_t node) const noexcept {
        const size_t page = node / kPageBits;
        return page < pages_.size() && pages_[page] &&
               ((pages_[page][node % kPageBits / 64] >> (node % 64)) & 1U) != 0;
    }

    // May throw; on a throw the set is unchanged.
    void insert(uint32_t node) {
        const size_t page = node / kPageBits;
        if (pages_.empty())
            pages_.resize((static_cast<size_t>(slots_) + kPageBits - 1) / kPageBits);
        if (!pages_[page])
            pages_[page] = std::make_unique<uint64_t[]>(kPageBits / 64); // zeroed
        pages_[page][node % kPageBits / 64] |= uint64_t{1} << (node % 64);
    }

private:
    static constexpr size_t kPageBits = 4096;

    uint32_t slots_;
    std::vector<std::unique_ptr<uint64_t[]>> pages_;
};

// Tag filters resolved to codes once per walk. A filter on a tag no entity
// ever carried admits nothing: kNoIndex matches no stored code.
struct Filter {
    bool on_node;
    uint32_t node_code;
    bool on_edge;
    uint32_t edge_code;

    Filter(const Store& store, int filter_node_tag, graph_lite_tag node_tag, int filter_edge_tag,
           graph_lite_tag edge_tag) noexcept
        : on_node(filter_node_tag != 0), node_code(store.find_node_tag(node_tag)),
          on_edge(filter_edge_tag != 0), edge_code(store.find_edge_tag(edge_tag)) {}

    bool admits_edge(const Store& store, uint32_t edge) const noexcept {
        return !on_edge || store.edge_tag_code(edge) == edge_code;
    }

    bool admits_node(const Store& store, uint32_t node) const noexcept {
        return !on_node || store.node_tag_code(node) == node_code;
    }
};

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
                             const Filter& filter, uint64_t max_depth, uint64_t max_results,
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

    NodeSet discovered(store.node_slots());
    NodeSet depth_blocked(store.node_slots());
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

graph_lite_status build_shortest_path(const graph_lite_graph& graph, graph_lite_id start,
                                      graph_lite_id target, graph_lite_walk_direction direction,
                                      const Filter& filter, std::vector<graph_lite_id>& path) {
    const Store& store = graph.store;
    const uint32_t origin = store.node_dense(start);
    const uint32_t goal = store.node_dense(target);
    if (origin == kNoIndex || goal == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    if (origin == goal) {
        path.push_back(start);
        return GRAPH_LITE_OK;
    }

    // Breadth-first; each queue entry remembers the entry that discovered it,
    // so the path is read back through the queue itself.
    struct Step {
        uint32_t node;
        uint32_t parent; // queue index; kNoIndex for the origin
    };

    // O(1) refusals before any graph-sized work: nothing leaves the origin, or
    // nothing enters the goal, in the walked direction.
    const bool reverse = direction == GRAPH_LITE_WALK_REVERSE;
    if ((reverse ? store.degree<false>(origin) : store.degree<true>(origin)) == 0 ||
        (reverse ? store.degree<true>(goal) : store.degree<false>(goal)) == 0)
        return GRAPH_LITE_ERR_NO_PATH;

    NodeSet discovered(store.node_slots());
    discovered.insert(origin);
    std::vector<Step> queue{{origin, kNoIndex}};
    bool found = false;
    for (size_t next = 0; next < queue.size() && !found; ++next) {
        const uint32_t current = queue[next].node;
        for_each_step(store, current, reverse, [&](uint32_t candidate, uint32_t edge) {
            if (found || !filter.admits_edge(store, edge) || discovered.contains(candidate) ||
                !filter.admits_node(store, candidate))
                return;
            discovered.insert(candidate);
            queue.push_back({candidate, static_cast<uint32_t>(next)});
            found = candidate == goal;
        });
    }
    if (!found)
        return GRAPH_LITE_ERR_NO_PATH;
    for (uint32_t at = static_cast<uint32_t>(queue.size() - 1); at != kNoIndex;
         at = queue[at].parent)
        path.push_back(store.node_id_at(queue[at].node));
    std::reverse(path.begin(), path.end());
    return GRAPH_LITE_OK;
}

graph_lite_status find_path(const graph_lite_graph* graph, graph_lite_id start,
                            graph_lite_id target, graph_lite_walk_direction direction,
                            int filter_node_tag, graph_lite_tag node_tag, int filter_edge_tag,
                            graph_lite_tag edge_tag, graph_lite_id* buffer, uint64_t capacity,
                            uint64_t* out_count) {
    if (!graph || !out_count || !valid_direction(direction) || (!buffer && capacity != 0))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded([&] {
        std::vector<graph_lite_id> path;
        const Filter filter(graph->store, filter_node_tag, node_tag, filter_edge_tag, edge_tag);
        const graph_lite_status status =
            build_shortest_path(*graph, start, target, direction, filter, path);
        if (status == GRAPH_LITE_ERR_NO_PATH) {
            *out_count = 0;
            return status;
        }
        if (status != GRAPH_LITE_OK)
            return status;
        *out_count = path.size();
        if (capacity < path.size())
            return GRAPH_LITE_ERR_BUFFER_TOO_SMALL;
        if (!path.empty())
            std::copy(path.begin(), path.end(), buffer);
        return GRAPH_LITE_OK;
    });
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
        const Filter filter(graph->store, filter_node_tag, node_tag, filter_edge_tag, edge_tag);
        const graph_lite_status status =
            build_walk(*graph, start, order, direction, filter, max_depth, max_results, *traversal);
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

graph_lite_status graph_lite_any_path(const graph_lite_graph* graph, graph_lite_id start,
                                      graph_lite_id target, graph_lite_walk_direction direction,
                                      int filter_node_tag, graph_lite_tag node_tag,
                                      int filter_edge_tag, graph_lite_tag edge_tag,
                                      graph_lite_id* buffer, uint64_t capacity,
                                      uint64_t* out_count) {
    return find_path(graph, start, target, direction, filter_node_tag, node_tag, filter_edge_tag,
                     edge_tag, buffer, capacity, out_count);
}

graph_lite_status graph_lite_shortest_path(const graph_lite_graph* graph, graph_lite_id start,
                                           graph_lite_id target,
                                           graph_lite_walk_direction direction, int filter_node_tag,
                                           graph_lite_tag node_tag, int filter_edge_tag,
                                           graph_lite_tag edge_tag, graph_lite_id* buffer,
                                           uint64_t capacity, uint64_t* out_count) {
    return find_path(graph, start, target, direction, filter_node_tag, node_tag, filter_edge_tag,
                     edge_tag, buffer, capacity, out_count);
}

} // extern "C"
