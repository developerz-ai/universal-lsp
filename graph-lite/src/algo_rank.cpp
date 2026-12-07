// graph_lite_pagerank: power iteration, pulling along the incoming CSR.
//
// Pull rather than push: each node writes only its own next score, reading
// its in-neighbours' contributions, so a round is one streaming pass with no
// scattered writes. Scores and per-edge shares are f32 (half the bytes per
// pass); every sum — a node's incoming shares, dangling mass, L1 change — is
// accumulated in double and each score rounded once, so a long sum does not
// drift. Everything runs in a fixed order on one thread, which
// is what makes the output bit-identical across runs and threads.
#include "graph-lite.h"

#include "algo_support.hpp"

#include <cmath>
#include <vector>

namespace {

using namespace graph_lite::internal;

// Teleport distribution: uniform over all nodes, or over the seeds.
graph_lite_status teleport(const Store& store, const Subgraph& graph, const graph_lite_id* seeds,
                           uint64_t seed_count, std::vector<float>& out) {
    const uint32_t n = graph.size();
    if (seed_count == 0) {
        out.assign(n, n == 0 ? 0.0F : 1.0F / static_cast<float>(n));
        return GRAPH_LITE_OK;
    }
    out.assign(n, 0.0F);
    uint64_t distinct = 0;
    for (uint64_t i = 0; i < seed_count; ++i) {
        const uint32_t dense = store.node_dense(seeds[i]);
        const uint32_t v = dense == kNoIndex ? kNoIndex : graph.local[dense];
        if (v == kNoIndex)
            return GRAPH_LITE_ERR_NOT_FOUND;
        if (out[v] == 0.0F) {
            out[v] = 1.0F;
            ++distinct;
        }
    }
    const float share = 1.0F / static_cast<float>(distinct);
    for (float& t : out)
        t *= share;
    return GRAPH_LITE_OK;
}

void iterate(const Subgraph& graph, const std::vector<float>& tele, double damping,
             uint32_t max_iterations, double tolerance, std::vector<float>& rank) {
    const uint32_t n = graph.size();
    std::vector<float> next(n);
    std::vector<float> contribution(n);
    rank = tele;
    for (uint32_t round = 0; round < max_iterations; ++round) {
        double dangling = 0;
        for (uint32_t u = 0; u < n; ++u) {
            const uint64_t degree = graph.out_off[u + 1] - graph.out_off[u];
            if (degree == 0)
                dangling += static_cast<double>(rank[u]);
            contribution[u] = degree == 0 ? 0.0F : rank[u] / static_cast<float>(degree);
        }
        double change = 0;
        for (uint32_t v = 0; v < n; ++v) {
            double pulled = 0; // a hub's many small shares would stall an f32 sum
            for (const uint32_t u : graph.in(v))
                pulled += static_cast<double>(contribution[u]);
            const auto t = static_cast<double>(tele[v]);
            next[v] = static_cast<float>((1.0 - damping) * t + damping * (pulled + dangling * t));
            change += std::fabs(static_cast<double>(next[v]) - static_cast<double>(rank[v]));
        }
        rank.swap(next);
        if (change <= tolerance)
            break;
    }
}

} // namespace

extern "C" {

graph_lite_status graph_lite_pagerank(const graph_lite_graph* graph,
                                      const graph_lite_filter* filter, double damping,
                                      uint32_t max_iterations, double tolerance,
                                      const graph_lite_id* seeds, uint64_t seed_count,
                                      graph_lite_id* ids, float* scores, uint64_t capacity,
                                      uint64_t* out_count) {
    if (!valid_output(graph, ids, scores, capacity, out_count) || !(damping >= 0.0) ||
        !(damping < 1.0) || !(tolerance >= 0.0) || (!seeds && seed_count > 0))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded_algo([&] {
        const Store& store = graph->store;
        const CompiledFilter compiled(store, filter);
        // Seeds first, without a mapping: a seed must be a live, admitted node.
        for (uint64_t i = 0; i < seed_count; ++i) {
            const uint32_t dense = store.node_dense(seeds[i]);
            if (dense == kNoIndex || !compiled.admits_node(store, dense))
                return GRAPH_LITE_ERR_NOT_FOUND;
        }
        graph_lite_status answer = GRAPH_LITE_OK;
        if (!sized(store, compiled, capacity, out_count, &answer))
            return answer;
        Subgraph sub = admitted_nodes(store, compiled);
        std::vector<float> tele;
        const graph_lite_status seeded = teleport(store, sub, seeds, seed_count, tele);
        if (seeded != GRAPH_LITE_OK)
            return seeded;
        with_edges(store, compiled, sub);
        std::vector<float> rank;
        iterate(sub, tele, damping, max_iterations, tolerance, rank);
        // Nothing below allocates: outputs are written all or not at all.
        write_ids(sub, ids);
        std::copy(rank.begin(), rank.end(), scores);
        *out_count = sub.size();
        return GRAPH_LITE_OK;
    });
}

} // extern "C"
