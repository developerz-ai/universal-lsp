#include "subgraph.hpp"

#include "huge_pages.hpp"

#include <algorithm>
#include <cstddef>
#include <new>

namespace graph_lite::internal {

uint64_t admitted_count(const Store& store, const CompiledFilter& filter) noexcept {
    if (filter.admits_every_node())
        return store.node_count();
    uint64_t count = 0;
    for (uint32_t node = 0; node < store.node_slots(); ++node)
        if (store.node_live(node) && filter.admits_node(store, node))
            ++count;
    return count;
}

Subgraph admitted_nodes(const Store& store, const CompiledFilter& filter) {
    Subgraph graph;
    const uint32_t slots = store.node_slots();
    graph.local.assign(slots, kNoIndex);
    size_t admitted = 0;
    for (uint32_t node = 0; node < slots; ++node)
        if (store.node_live(node) && filter.admits_node(store, node)) {
            graph.local[node] = 0; // marked: the number follows once they are in order
            ++admitted;
        }
    graph.dense.reserve(admitted);
    for (uint32_t node = 0; node < slots; ++node)
        if (graph.local[node] != kNoIndex)
            graph.dense.push_back(node);
    if (!store.nodes_in_id_order()) // late ids (store.hpp): restore id order
        std::sort(graph.dense.begin(), graph.dense.end(), [&store](uint32_t a, uint32_t b) {
            return store.node_id_at(a) < store.node_id_at(b);
        });
    graph.ids.reserve(graph.dense.size());
    for (uint32_t v = 0; v < graph.dense.size(); ++v) {
        graph.local[graph.dense[v]] = v;
        graph.ids.push_back(store.node_id_at(graph.dense[v]));
    }
    return graph;
}

namespace {

// The admitted edges between admitted nodes a node sources (Out) or receives.
template <bool Out>
uint32_t admitted_degree(const Store& store, const CompiledFilter& filter, const Subgraph& graph,
                         uint32_t v) noexcept {
    const bool all_nodes = filter.admits_every_node();
    uint32_t degree = 0;
    store.for_each_adjacent<Out>(graph.dense[v], [&](uint32_t w, uint32_t edge) noexcept {
        if ((all_nodes || graph.local[w] != kNoIndex) && filter.admits_edge(store, edge))
            ++degree;
    });
    return degree;
}

// What to reserve for a copy before reading an edge: an upper bound on what the
// filter admits, but only once a lower bound proves the copy fills two thirds of
// it, so the room is never more than growing would take. 0, leaving the list to
// grow, when the counts at hand prove nothing: a busy node's every edge may lead
// to nodes the filter leaves out. Counting exactly would read them all twice.
size_t provable_room(const Store& store, const CompiledFilter& filter, const Subgraph& graph) {
    if (graph.admitted_edges != SIZE_MAX)
        return graph.admitted_edges;
    const uint64_t live = store.edge_count();
    // Of `live` edges, at least a + b - live are in two sets of a and b.
    const auto common = [live](uint64_t a, uint64_t b) {
        return a + b > live ? a + b - live : uint64_t{0};
    };
    uint64_t least = live;
    uint64_t most = live;
    if (!filter.admits_every_node()) {
        uint64_t leaving = 0;
        uint64_t entering = 0;
        for (const uint32_t node : graph.dense) {
            leaving += store.degree<true>(node);
            entering += store.degree<false>(node);
        }
        least = common(leaving, entering);
        most = std::min(leaving, entering);
    }
    // A filter on edges can only lower both: no use at zero, or hopeless already.
    if (most > 0 && most - least <= most / 3 && !filter.admits_every_edge_tag()) {
        const uint64_t tagged = filter.tagged_edges(store.base());
        const uint64_t pending = store.pending_work(); // removed since, or not counted yet
        least = common(least, tagged > pending ? tagged - pending : 0);
        most = std::min(most, tagged + store.delta().edge_count());
    }
    return most - least <= most / 3 ? static_cast<size_t>(most) : 0;
}

// One direction's lists, in one pass over the adjacency the store holds in
// that direction: transposing the other one would scatter a write per edge
// instead. Every list ascends by edge id, whatever state the store is in: that
// order is part of an algorithm's answer when it sums along a list.
template <bool Out>
void fill(const Store& store, const CompiledFilter& filter, const Subgraph& graph,
          std::vector<uint32_t>& off, std::vector<uint32_t>& nbr) {
    const uint32_t n = graph.size();
    // Every live node admitted: every live edge's endpoints are too. And when
    // every slot is admitted in id order, local == dense.
    const bool all_nodes = filter.admits_every_node();
    const bool identity = all_nodes && n == store.node_slots() && store.nodes_in_id_order();
    const bool in_order = store.edges_in_id_order();
    const uint32_t* const local_of = graph.local.data();
    for (uint32_t v = 0; v < n; ++v) {
        store.for_each_adjacent<Out>(graph.dense[v], [&, local_of, all_nodes, identity,
                                                      in_order](uint32_t w, uint32_t edge) {
            if ((!all_nodes && local_of[w] == kNoIndex) || !filter.admits_edge(store, edge))
                return;
            nbr.push_back(!in_order ? edge : identity ? w : local_of[w]);
        });
        if (!in_order) { // late edges: order the edges where they lie, then name their ends
            const auto row = nbr.begin() + static_cast<std::ptrdiff_t>(off[v]);
            std::sort(row, nbr.end(), [&store](uint32_t a, uint32_t b) {
                return store.edge_id_at(a) < store.edge_id_at(b);
            });
            std::transform(row, nbr.end(), row, [&](uint32_t edge) {
                return local_of[Out ? store.edge_to(edge) : store.edge_from(edge)];
            });
        }
        off[v + 1] = static_cast<uint32_t>(nbr.size());
    }
}

template <bool Out>
void lists(const Store& store, const CompiledFilter& filter, Subgraph& graph,
           std::vector<uint32_t>& off, std::vector<uint32_t>& nbr) {
    if (filter.admits_everything() && store.pending_work() == 0) {
        // Freshly compacted, nothing filtered: the base CSR already is the
        // answer, and local index == dense index.
        const BaseSegment& base = store.base();
        const auto& base_off = Out ? base.out_off : base.in_off;
        const auto& base_nbr = Out ? base.out_nbr : base.in_nbr;
        if (base_off.empty())
            off.assign(size_t{1}, 0);
        else
            off.assign(base_off.begin(), base_off.end());
        reserve_huge(nbr, base_nbr.size());
        nbr.assign(base_nbr.begin(), base_nbr.end());
        return;
    }
    off.assign(static_cast<size_t>(graph.size()) + 1, 0);
    nbr.clear();
    try {
        reserve_huge(nbr, provable_room(store, filter, graph));
        fill<Out>(store, filter, graph, off, nbr);
    } catch (const std::bad_alloc&) {
        // Room to grow was refused; the copy itself may still fit. Count it, and
        // ask for exactly that: only this refusal is the caller's.
        std::vector<uint32_t>().swap(nbr);
        size_t edges = 0;
        for (uint32_t v = 0; v < graph.size(); ++v)
            edges += admitted_degree<Out>(store, filter, graph, v);
        nbr.reserve(edges);
        fill<Out>(store, filter, graph, off, nbr);
    }
    graph.admitted_edges = nbr.size();
}

} // namespace

void with_out_edges(const Store& store, const CompiledFilter& filter, Subgraph& graph) {
    lists<true>(store, filter, graph, graph.out_off, graph.out_nbr);
}

void with_in_edges(const Store& store, const CompiledFilter& filter, Subgraph& graph) {
    lists<false>(store, filter, graph, graph.in_off, graph.in_nbr);
}

void with_out_degrees(const Store& store, const CompiledFilter& filter, Subgraph& graph) {
    graph.out_degree.assign(graph.size(), 0);
    size_t edges = 0;
    for (uint32_t v = 0; v < graph.size(); ++v) {
        graph.out_degree[v] =
            filter.admits_everything()
                ? static_cast<uint32_t>(store.degree<true>(graph.dense[v])) // O(1)
                : admitted_degree<true>(store, filter, graph, v);
        edges += graph.out_degree[v];
    }
    graph.admitted_edges = edges;
}

} // namespace graph_lite::internal
