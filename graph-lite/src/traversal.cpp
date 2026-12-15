// Native graph traversal at the C ABI seam. The result snapshot owns only ids,
// so it is readable after its source graph changes or is destroyed. Path
// queries live in paths.cpp.
#include "graph-lite.h"

#include "filter.hpp"
#include "huge_pages.hpp"
#include "prefetch.hpp"
#include "store.hpp"
#include "visited.hpp"

#include <algorithm>
#include <memory>
#include <span>
#include <vector>

struct graph_lite_traversal {
    std::vector<graph_lite_id> ids;
    size_t position = 0;
    bool partial = false;
};

namespace {

using graph_lite::internal::CompiledFilter;
using graph_lite::internal::kNoIndex;
using graph_lite::internal::prefetch;
using graph_lite::internal::reserve_huge;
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

// What bounds a walk besides the graph itself.
struct Limits {
    uint64_t depth;
    uint64_t results;

    // The most nodes the walk may insert, with the edges it may scan to find
    // them (UINT64_MAX: no bound worth presizing for).
    [[nodiscard]] uint64_t expected(const Store& store) const noexcept {
        return results >= store.node_slots()
                   ? UINT64_MAX
                   : (results + 1) * (1 + store.edge_count() / (store.node_count() + 1));
    }
};

// Asks for the parts of the base a queued node's expansion reads, far enough
// ahead that they arrive first. On a graph whose neighbours are scattered those
// are the reads that miss cache: the node's offsets, then its slice.
template <bool Out>
class Lookahead {
public:
    explicit Lookahead(const Store& store)
        : offsets_(Out ? store.base().out_off : store.base().in_off),
          neighbors_(Out ? store.base().out_nbr : store.base().in_nbr),
          base_nodes_(store.base().node_count()) {}

    // `queue` holds `tail` nodes; the one at `head` is about to be expanded.
    // Both ends of each are asked for: a node's two offsets straddle a cache
    // line one time in eight, and a slice of five neighbours crosses one about
    // one time in three. A read left out waits for memory like any other.
    void operator()(const uint32_t* queue, size_t head, size_t tail) const noexcept {
        if (head + kOffsets < tail && queue[head + kOffsets] < base_nodes_) {
            const uint64_t* const offsets = &offsets_[queue[head + kOffsets]];
            prefetch(offsets);
            prefetch(offsets + 1);
        }
        if (head + kSlice < tail && queue[head + kSlice] < base_nodes_) {
            const uint64_t* const offsets = &offsets_[queue[head + kSlice]];
            prefetch(neighbors_.data() + offsets[0]);
            if (offsets[1] > offsets[0])
                prefetch(neighbors_.data() + offsets[1] - 1);
        }
    }

private:
    static constexpr size_t kOffsets = 32; // nodes ahead; the slice needs its offset first
    static constexpr size_t kSlice = 16;

    std::span<const uint64_t> offsets_;
    std::span<const uint32_t> neighbors_;
    uint32_t base_nodes_;
};

// The queue of a breadth-first walk: the nodes admitted so far, in order. Room
// is kept ahead of the tail so the unfiltered inner loop can write an entry
// before it knows whether to keep it; the vector's size is that room, `tail`
// the entries that count.
class Frontier {
public:
    explicit Frontier(std::vector<uint32_t>& nodes) noexcept : nodes_(nodes) {}

    [[nodiscard]] size_t tail() const noexcept { return tail_; }

    [[nodiscard]] const uint32_t* data() const noexcept { return nodes_.data(); }

    void push(uint32_t node) {
        *room(1) = node;
        ++tail_;
    }

    // Writable entries from the tail on, without growing.
    [[nodiscard]] size_t spare() const noexcept { return nodes_.size() - tail_; }

    // Where the next entry goes, with at least `extra` writable ones from there.
    [[nodiscard]] uint32_t* room(size_t extra) {
        if (nodes_.size() - tail_ < extra) {
            const size_t grown = std::max({tail_ + extra, nodes_.size() * 2, size_t{16}});
            reserve_huge(nodes_, grown);
            nodes_.resize(grown);
        }
        return nodes_.data() + tail_;
    }

    void keep(size_t added) noexcept { tail_ += added; }

    // The walk is over: the vector is the answer.
    void settle() noexcept { nodes_.resize(tail_); }

private:
    std::vector<uint32_t>& nodes_;
    size_t tail_ = 0;
};

// Entries of one slice the unfiltered step writes before it keeps any.
constexpr size_t kStepEntries = 4096;

// Nodes leave the queue in the order they joined it, a level at a time, so the
// queue is the answer. A node a limit keeps out can never join later — every
// shallower node was expanded before it was met — so the first one decides
// `partial` and ends the walk.
template <bool Out>
bool breadth_first(const Store& store, uint32_t origin, const CompiledFilter& filter,
                   const Limits& limits, std::vector<uint32_t>& nodes) {
    const bool unfiltered = filter.admits_everything();
    const Lookahead<Out> look_ahead(store);
    Visited discovered(store.node_slots(), limits.expected(store));
    Frontier queue(nodes);
    discovered.insert(origin);
    queue.push(origin);
    bool partial = false;
    uint64_t depth = 0;
    size_t level_end = 1;
    for (size_t head = 0; head < queue.tail() && !partial; ++head) {
        if (head == level_end) {
            ++depth;
            level_end = queue.tail();
        }
        look_ahead(queue.data(), head, queue.tail());
        const uint32_t node = queue.data()[head];
        if (unfiltered && depth < limits.depth && limits.results >= store.node_count()) {
            // Nothing can refuse a candidate but having been met. Where one
            // array holds the node's whole adjacency and the set is a bitmap,
            // each entry is tested, marked and queued without a branch: the
            // entry is written first and kept only if its bit was clear.
            std::span<const uint32_t> slice;
            uint64_t* const bits = discovered.flat_bits();
            if (bits != nullptr && store.whole_slice<Out>(node, slice)) {
                // A part at a time: the room asked for ahead of the tail is then
                // bounded, however many parallel edges one node has.
                for (size_t done = 0; done < slice.size(); done += kStepEntries) {
                    const auto part =
                        slice.subspan(done, std::min(slice.size() - done, kStepEntries));
                    if (queue.spare() < part.size()) {
                        // Writing first would grow the queue for entries it may
                        // not keep — double a full one for a single edge back
                        // to a node already met. Here the bit decides first.
                        for (const uint32_t candidate : part)
                            if (discovered.insert(candidate))
                                queue.push(candidate);
                        continue;
                    }
                    uint32_t* const out = queue.room(part.size());
                    size_t added = 0;
                    for (const uint32_t candidate : part) {
                        uint64_t& word = bits[candidate / 64];
                        const uint64_t bit = uint64_t{1} << (candidate % 64);
                        out[added] = candidate;
                        added += (word & bit) == 0 ? size_t{1} : size_t{0};
                        word |= bit;
                    }
                    queue.keep(added);
                }
                continue;
            }
            store.for_each_adjacent<Out>(node, [&](uint32_t candidate, uint32_t) {
                if (discovered.insert(candidate))
                    queue.push(candidate);
            });
            continue;
        }
        store.for_each_adjacent<Out>(node, [&](uint32_t candidate, uint32_t edge) {
            if (!filter.admits_edge(store, edge) || discovered.contains(candidate) ||
                !filter.admits_node(store, candidate))
                return true;
            if (depth >= limits.depth || queue.tail() >= limits.results) {
                partial = true;
                return false;
            }
            discovered.insert(candidate);
            queue.push(candidate);
            return true;
        });
    }
    queue.settle();
    return partial;
}

// The latest admitted node is expanded first. A node met at the depth limit may
// still join through a shorter route later, so those are settled at the end.
template <bool Out>
bool depth_first(const Store& store, uint32_t origin, const CompiledFilter& filter,
                 const Limits& limits, std::vector<uint32_t>& visited) {
    struct Work {
        uint32_t node;
        uint64_t depth;
    };

    Visited discovered(store.node_slots(), limits.expected(store));
    Visited depth_blocked(store.node_slots(), limits.expected(store));
    std::vector<uint32_t> blocked;
    std::vector<Work> work{{origin, 0}};
    discovered.insert(origin);
    uint64_t admitted = 1;
    bool partial = false;
    while (!work.empty()) {
        const Work current = work.back();
        work.pop_back();
        visited.push_back(current.node);
        if (partial) // full, and known to be: the rest only empties the stack
            continue;
        store.for_each_adjacent<Out>(current.node, [&](uint32_t candidate, uint32_t edge) {
            if (!filter.admits_edge(store, edge) || discovered.contains(candidate) ||
                !filter.admits_node(store, candidate))
                return true;
            if (current.depth >= limits.depth) {
                if (depth_blocked.insert(candidate))
                    blocked.push_back(candidate);
                return true;
            }
            if (admitted >= limits.results) {
                partial = true;
                return false;
            }
            discovered.insert(candidate);
            ++admitted;
            work.push_back({candidate, current.depth + 1});
            return true;
        });
    }
    return partial || std::any_of(blocked.begin(), blocked.end(), [&](uint32_t candidate) {
               return !discovered.contains(candidate);
           });
}

// The ids of `nodes`, in order. A base whose ids are consecutive — a graph
// built in one go, nothing removed before its last compaction — names a node by
// arithmetic. Any other base is one scattered read per node, asked for ahead.
void write_ids(const Store& store, const std::vector<uint32_t>& nodes,
               std::vector<graph_lite_id>& ids) {
    constexpr size_t kAhead = 16;
    const std::span<const uint64_t> base_ids = store.base().node_ids;
    const size_t base_nodes = base_ids.size();
    const bool consecutive = base_nodes > 0 && base_ids.back() - base_ids.front() == base_nodes - 1;
    const graph_lite_id first = consecutive ? base_ids.front() : 0;
    reserve_huge(ids, nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) {
        const uint32_t node = nodes[i];
        if (consecutive && node < base_nodes) {
            ids.push_back(first + node);
            continue;
        }
        if (i + kAhead < nodes.size() && nodes[i + kAhead] < base_nodes)
            prefetch(&base_ids[nodes[i + kAhead]]);
        ids.push_back(store.node_id_at(node));
    }
}

graph_lite_status build_walk(const graph_lite_graph& graph, graph_lite_id start,
                             graph_lite_walk_order order, graph_lite_walk_direction direction,
                             const CompiledFilter& filter, const Limits& limits,
                             graph_lite_traversal& traversal) {
    const Store& store = graph.store;
    const uint32_t origin = store.node_dense(start);
    if (origin == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;

    if (limits.results == 0) { // nothing may be admitted: answer before allocating
        traversal.partial = true;
        return GRAPH_LITE_OK;
    }
    const bool out = direction == GRAPH_LITE_WALK_FORWARD;
    if ((out ? store.degree<true>(origin) : store.degree<false>(origin)) == 0) {
        traversal.ids.push_back(start); // a dead end: the walk is the origin alone
        return GRAPH_LITE_OK;
    }

    std::vector<uint32_t> visited;
    const auto run = order == GRAPH_LITE_WALK_BREADTH_FIRST
                         ? (out ? breadth_first<true> : breadth_first<false>)
                         : (out ? depth_first<true> : depth_first<false>);
    traversal.partial = run(store, origin, filter, limits, visited);
    write_ids(store, visited, traversal.ids);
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
        const graph_lite_status status = build_walk(*graph, start, order, direction, filter,
                                                    {max_depth, max_results}, *traversal);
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
                                                    {max_depth, max_results}, *traversal);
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
