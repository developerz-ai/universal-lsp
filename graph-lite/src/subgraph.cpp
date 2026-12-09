#include "subgraph.hpp"

#include <algorithm>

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
    for (uint32_t node = 0; node < slots; ++node)
        if (store.node_live(node) && filter.admits_node(store, node))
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

// Out lists from the store: count, prefix-sum, fill. Each list keeps
// adjacency order.
void out_lists(const Store& store, const CompiledFilter& filter, Subgraph& graph) {
    const uint32_t n = graph.size();
    if (filter.admits_everything() && store.pending_work() == 0) {
        // Freshly compacted, nothing filtered: the base out CSR already is the
        // answer, and local index == dense index.
        const BaseSegment& base = store.base();
        graph.out_off.assign(n + size_t{1}, 0);
        if (!base.out_off.empty())
            std::copy(base.out_off.begin(), base.out_off.end(), graph.out_off.begin());
        graph.out_nbr.assign(base.out_nbr.begin(), base.out_nbr.end());
        return;
    }
    graph.out_off.assign(static_cast<size_t>(n) + 1, 0);
    // Every live node admitted: every live edge's endpoints are admitted too,
    // so with no edge filter a node's count is its live out-degree, read in
    // O(1). And when every slot is admitted in id order, local == dense.
    const bool all_nodes = filter.admits_every_node();
    const bool identity = all_nodes && n == store.node_slots() && store.nodes_in_id_order();
    for (uint32_t v = 0; v < n; ++v) {
        if (filter.admits_everything())
            graph.out_off[v + 1] = static_cast<uint32_t>(store.degree<true>(graph.dense[v]));
        else
            store.for_each_adjacent<true>(graph.dense[v], [&](uint32_t to, uint32_t edge) noexcept {
                if ((all_nodes || graph.local[to] != kNoIndex) && filter.admits_edge(store, edge))
                    ++graph.out_off[v + 1];
            });
    }
    for (uint32_t v = 0; v < n; ++v)
        graph.out_off[v + 1] += graph.out_off[v];
    graph.out_nbr.resize(graph.out_off[n]);
    for (uint32_t v = 0; v < n; ++v) {
        uint32_t at = graph.out_off[v];
        store.for_each_adjacent<true>(graph.dense[v], [&](uint32_t to, uint32_t edge) noexcept {
            if ((all_nodes || graph.local[to] != kNoIndex) && filter.admits_edge(store, edge))
                graph.out_nbr[at++] = identity ? to : graph.local[to];
        });
    }
}

} // namespace

void with_edges(const Store& store, const CompiledFilter& filter, Subgraph& graph) {
    const uint32_t n = graph.size();
    out_lists(store, filter, graph);
    // In lists: the transpose, by counting sort over the out lists, so each
    // in list ascends by source whichever way the out lists were made.
    graph.in_off.assign(static_cast<size_t>(n) + 1, 0);
    for (const uint32_t to : graph.out_nbr)
        ++graph.in_off[static_cast<size_t>(to) + 1];
    for (uint32_t v = 0; v < n; ++v)
        graph.in_off[v + 1] += graph.in_off[v];
    graph.in_nbr.resize(graph.out_nbr.size());
    std::vector<uint32_t> cursor(graph.in_off.begin(), graph.in_off.end() - 1);
    for (uint32_t v = 0; v < n; ++v)
        for (const uint32_t to : graph.out(v))
            graph.in_nbr[cursor[to]++] = v;
}

} // namespace graph_lite::internal
