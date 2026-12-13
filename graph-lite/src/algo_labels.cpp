// graph_lite_label_propagation: asynchronous label propagation in a fixed
// order. Rounds visit nodes ascending; a node takes the label most frequent
// among its neighbours — out and in lists both, so an edge votes once from
// each end and a self-loop votes twice for the node's own label — with ties
// going to the smallest label. Labels are local indices, and local order is
// id order, so "smallest label" is "smallest id". A fixed visit order and a
// total tie-break are what make the result reproducible.
#include "graph-lite.h"

#include "algo_support.hpp"

#include <vector>

namespace {

using namespace graph_lite::internal;

void propagate(const Subgraph& graph, uint32_t max_iterations, std::vector<uint32_t>& label) {
    const uint32_t n = graph.size();
    label.resize(n);
    for (uint32_t v = 0; v < n; ++v)
        label[v] = v;
    std::vector<uint64_t> votes(n, 0); // per label, reset through `seen`; u64: a
                                       // self-loop votes twice, and 2^31 of them must not wrap
    std::vector<uint32_t> seen;
    for (uint32_t round = 0; round < max_iterations; ++round) {
        bool changed = false;
        for (uint32_t v = 0; v < n; ++v) {
            const auto count = [&](uint32_t w) {
                if (votes[label[w]]++ == 0)
                    seen.push_back(label[w]);
            };
            for (const uint32_t w : graph.out(v))
                count(w);
            for (const uint32_t w : graph.in(v))
                count(w);
            if (seen.empty())
                continue; // no neighbours: keeps its own label
            uint32_t best = seen.front();
            for (const uint32_t candidate : seen)
                if (votes[candidate] > votes[best] ||
                    (votes[candidate] == votes[best] && candidate < best))
                    best = candidate;
            for (const uint32_t candidate : seen)
                votes[candidate] = 0;
            seen.clear();
            if (best != label[v]) {
                label[v] = best;
                changed = true;
            }
        }
        if (!changed)
            break;
    }
}

} // namespace

extern "C" {

graph_lite_status graph_lite_label_propagation(const graph_lite_graph* graph,
                                               const graph_lite_filter* filter,
                                               uint32_t max_iterations, graph_lite_id* ids,
                                               graph_lite_id* labels, uint64_t capacity,
                                               uint64_t* out_count, uint64_t* out_communities) {
    if (!valid_output(graph, ids, labels, capacity, out_count))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded_algo([&] {
        const Store& store = graph->store;
        const CompiledFilter compiled(store, filter);
        graph_lite_status answer = GRAPH_LITE_OK;
        if (!sized(store, compiled, capacity, out_count, &answer)) {
            if (answer == GRAPH_LITE_OK && out_communities)
                *out_communities = 0;
            return answer;
        }
        Subgraph sub = admitted_nodes(store, compiled);
        with_out_edges(store, compiled, sub);
        with_in_edges(store, compiled, sub);
        std::vector<uint32_t> label;
        propagate(sub, max_iterations, label);
        std::vector<uint8_t> used(sub.size(), 0);
        uint64_t communities = 0;
        for (const uint32_t l : label)
            if (!used[l]) {
                used[l] = 1;
                ++communities;
            }
        // Nothing below allocates: outputs are written all or not at all.
        write_ids(sub, ids);
        for (uint32_t v = 0; v < sub.size(); ++v)
            labels[v] = sub.ids[label[v]];
        *out_count = sub.size();
        if (out_communities)
            *out_communities = communities;
        return GRAPH_LITE_OK;
    });
}

} // extern "C"
