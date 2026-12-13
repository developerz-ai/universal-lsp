#include "subgraph.hpp"

#include <algorithm>
#include <utility>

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
    if (filter.admits_every_node())
        graph.dense.reserve(static_cast<size_t>(store.node_count()));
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

// No fewer than the admitted edges, from what is already counted: the live
// edges, the members of the admitted tags (exact once compacted), the degrees of
// the admitted nodes. Reading the edges to count them exactly doubles the time of
// a filter that leaves few; growing the list as it fills holds two of it at once.
template <bool Out>
size_t most_edges(const Store& store, const CompiledFilter& filter,
                  const Subgraph& graph) noexcept {
    uint64_t most = std::min(store.edge_count(), uint64_t{graph.admitted_edges});
    if (graph.admitted_edges != SIZE_MAX || filter.admits_everything())
        return static_cast<size_t>(most);
    const Postings& tags = store.base().edge_postings;
    uint64_t tagged = store.delta().edge_count();
    for (uint32_t code = 0; uint64_t{code} + 1 < tags.offsets.size(); ++code)
        if (filter.admits_edge_code(code))
            tagged += tags.of(code).size();
    most = std::min(most, tagged);
    if (!filter.admits_every_node()) {
        uint64_t incident = 0;
        for (const uint32_t node : graph.dense)
            incident += store.degree<Out>(node);
        most = std::min(most, incident);
    }
    return static_cast<size_t>(most);
}

// One direction's lists, in one pass over the adjacency the store holds in
// that direction: transposing the other one would scatter a write per edge
// instead. Every list ascends by edge id, whatever state the store is in: that
// order is part of an algorithm's answer when it sums along a list.
template <bool Out>
void lists(const Store& store, const CompiledFilter& filter, Subgraph& graph,
           std::vector<uint32_t>& off, std::vector<uint32_t>& nbr) {
    const uint32_t n = graph.size();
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
        nbr.assign(base_nbr.begin(), base_nbr.end());
        return;
    }
    off.assign(static_cast<size_t>(n) + 1, 0);
    nbr.clear();
    nbr.reserve(most_edges<Out>(store, filter, graph));
    // Every live node admitted: every live edge's endpoints are too. And when
    // every slot is admitted in id order, local == dense.
    const bool all_nodes = filter.admits_every_node();
    const bool identity = all_nodes && n == store.node_slots() && store.nodes_in_id_order();
    const bool in_order = store.edges_in_id_order();
    std::vector<std::pair<graph_lite_id, uint32_t>> row; // late edges only: (edge id, neighbour)
    for (uint32_t v = 0; v < n; ++v) {
        store.for_each_adjacent<Out>(graph.dense[v], [&](uint32_t w, uint32_t edge) {
            if ((!all_nodes && graph.local[w] == kNoIndex) || !filter.admits_edge(store, edge))
                return;
            const uint32_t local = identity ? w : graph.local[w];
            if (in_order)
                nbr.push_back(local);
            else
                row.emplace_back(store.edge_id_at(edge), local);
        });
        if (!in_order) {
            std::sort(row.begin(), row.end()); // edge ids are distinct
            for (const auto& [id, local] : row)
                nbr.push_back(local);
            row.clear();
        }
        off[v + 1] = static_cast<uint32_t>(nbr.size());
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
    const bool all_nodes = filter.admits_every_node();
    graph.out_degree.assign(graph.size(), 0);
    size_t edges = 0;
    for (uint32_t v = 0; v < graph.size(); ++v) {
        uint32_t& degree = graph.out_degree[v];
        if (filter.admits_everything())
            degree = static_cast<uint32_t>(store.degree<true>(graph.dense[v])); // O(1)
        else
            store.for_each_adjacent<true>(graph.dense[v], [&](uint32_t to, uint32_t edge) noexcept {
                if ((all_nodes || graph.local[to] != kNoIndex) && filter.admits_edge(store, edge))
                    ++degree;
            });
        edges += degree;
    }
    graph.admitted_edges = edges;
}

} // namespace graph_lite::internal
