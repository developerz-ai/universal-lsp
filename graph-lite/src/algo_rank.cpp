// graph_lite_pagerank: power iteration, pulling along the incoming CSR.
//
// Pull rather than push: each node writes only its own next score, reading
// its in-neighbours' contributions, so a round is one streaming pass with no
// scattered writes. Everything — teleport, ranks, shares, sums — is double
// through the iteration, and each score is rounded to f32 once, on output:
// f32 state rounds every round, which can stall a long sum or trap a
// near-1 damping in a cycle that exact arithmetic would leave. Everything runs
// in a fixed order on one thread, which is what makes the output
// bit-identical across runs and threads.
#include "graph-lite.h"

#include "algo_support.hpp"
#include "huge_pages.hpp"
#include "prefetch.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

using namespace graph_lite::internal;

// Teleport distribution: uniform over all nodes — one value, so a round
// streams no array for it — or over the seeds.
struct Teleport {
    double uniform = 0;
    std::vector<double> weights; // personalized: per node; empty when uniform

    [[nodiscard]] double at(uint32_t v) const noexcept {
        return weights.empty() ? uniform : weights[v];
    }
};

graph_lite_status teleport(const Store& store, const Subgraph& graph, const graph_lite_id* seeds,
                           uint64_t seed_count, Teleport& tele) {
    const uint32_t n = graph.size();
    if (seed_count == 0) {
        tele.uniform = n == 0 ? 0.0 : 1.0 / static_cast<double>(n);
        return GRAPH_LITE_OK;
    }
    std::vector<double>& out = tele.weights;
    out.assign(n, 0.0);
    uint64_t distinct = 0;
    for (uint64_t i = 0; i < seed_count; ++i) {
        const uint32_t dense = store.node_dense(seeds[i]);
        const uint32_t v = dense == kNoIndex ? kNoIndex : graph.local[dense];
        if (v == kNoIndex)
            return GRAPH_LITE_ERR_NOT_FOUND;
        if (out[v] == 0.0) {
            out[v] = 1.0;
            ++distinct;
        }
    }
    const double share = 1.0 / static_cast<double>(distinct);
    for (double& t : out)
        t *= share;
    return GRAPH_LITE_OK;
}

// What a node passes along each out-edge next round: its rank split evenly,
// or nothing from a node with no out-edges — that rank is `dangling`,
// redistributed by the teleport distribution instead.
inline double share_of(const Subgraph& graph, uint32_t v, double rank, double& dangling) {
    const uint32_t degree = graph.out_degree[v];
    if (degree == 0) {
        dangling += rank;
        return 0.0;
    }
    return rank / static_cast<double>(degree);
}

// One pass per round: node v's new rank is pulled, and its share for the
// next round computed while v is in cache. Shares are double-buffered, since
// later nodes of this round still read v's current one; ranks are updated in
// place, since only v reads its own. A sum runs in ascending edge-id order
// (subgraph.cpp), the same in every storage state of one graph.
//
// The pulls are the cost: one read of `share` per edge, at a neighbour that is
// anywhere. The incoming lists lie back to back, so the share an edge will
// read kAhead entries from now is known already and asked for here; the sums
// themselves are unchanged.
void iterate(const Subgraph& graph, const Teleport& tele, double damping, uint32_t max_iterations,
             double tolerance, std::vector<double>& rank) {
    constexpr size_t kAhead = 48; // edges; far enough for a miss, near enough to stay in cache
    const uint32_t n = graph.size();
    std::vector<double> share;
    std::vector<double> next_share;
    resize_huge(share, n);
    resize_huge(next_share, n);
    resize_huge(rank, n);
    for (uint32_t v = 0; v < n; ++v)
        rank[v] = tele.at(v);
    double dangling = 0;
    for (uint32_t v = 0; v < n; ++v)
        share[v] = share_of(graph, v, rank[v], dangling);
    const uint32_t* const sources = graph.in_nbr.data();
    const size_t edges = graph.in_nbr.size();
    const size_t hinted = edges > kAhead ? edges - kAhead : 0; // entries with one kAhead on
    for (uint32_t round = 0; round < max_iterations; ++round) {
        double change = 0;
        double next_dangling = 0;
        const double* const from = share.data();
        for (uint32_t v = 0; v < n; ++v) {
            double pulled = 0;
            size_t at = graph.in_off[v];
            const size_t end = graph.in_off[v + 1];
            for (const size_t near = std::min(end, hinted); at < near; ++at) {
                prefetch(from + sources[at + kAhead]);
                pulled += from[sources[at]];
            }
            for (; at < end; ++at)
                pulled += from[sources[at]];
            const double t = tele.at(v);
            const double ranked = (1.0 - damping) * t + damping * (pulled + dangling * t);
            change += std::fabs(ranked - rank[v]);
            rank[v] = ranked;
            next_share[v] = share_of(graph, v, ranked, next_dangling);
        }
        share.swap(next_share);
        dangling = next_dangling;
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
        Teleport tele;
        const graph_lite_status seeded = teleport(store, sub, seeds, seed_count, tele);
        if (seeded != GRAPH_LITE_OK)
            return seeded;
        with_out_degrees(store, compiled, sub); // first: it counts what the copy holds
        with_in_edges(store, compiled, sub);
        std::vector<double> rank;
        iterate(sub, tele, damping, max_iterations, tolerance, rank);
        // Nothing below allocates: outputs are written all or not at all.
        write_ids(sub, ids);
        for (uint32_t v = 0; v < sub.size(); ++v)
            scores[v] = static_cast<float>(rank[v]); // the one rounding
        *out_count = sub.size();
        return GRAPH_LITE_OK;
    });
}

} // extern "C"
