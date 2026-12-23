// Global PageRank over calls + references + imports, recomputed after a
// settle only when more than 1% of the graph's edges changed since the last
// run; personalized PageRank on demand (context packs seed it from the
// symbols an agent is looking at).
//
// Push iteration over a CSR of out-edges built from the graph: each node
// hands its share to its targets. The targets of most edges are the few
// symbols everything calls, so the writes stay in cache where a pull over
// in-edges would read a random source per edge. Candidate edges count
// 1/candidates each, so an ambiguous call spreads one vote, not K.
//
// Every run starts from the restart vector, never from the last run's
// scores. Measured on a 1M-node graph with 1% of its edges moved, a warm
// start saves 3 iterations of 17 and leaves a quarter of the stored scores
// different from a cold run of the same graph: scores would depend on the
// edits that led to a graph, not on the graph, and nodes the graph cannot
// tell apart would stop tying exactly (consumers break ties by path).
//
// When graph-lite ships graph_lite_pagerank (plan slice 05), the CSR build and
// iteration here are replaced by that call.
#ifndef ULSP_ANALYSIS_RANK_PAGERANK_JOB_HPP
#define ULSP_ANALYSIS_RANK_PAGERANK_JOB_HPP

#include "analysis/graph/code_graph.hpp"
#include "analysis/index/symbol_table.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace ulsp::analysis::rank {

/// Out-edge CSR: out_offsets[u] .. out_offsets[u + 1] index targets/weights.
/// A node's edges are sorted by (target, weight): what a node receives is
/// then summed in one order whatever order its edges were added in.
struct Csr {
    std::vector<std::uint32_t> out_offsets;
    std::vector<std::uint32_t> targets;
    std::vector<float> weights;
    /// Sum of out-edge weights per node (the divisor of its vote).
    std::vector<float> out_weight;

    std::uint32_t nodes() const noexcept {
        return out_offsets.empty() ? 0 : static_cast<std::uint32_t>(out_offsets.size() - 1);
    }
};

struct PageRankOptions {
    double damping = 0.85;
    std::uint32_t max_iterations = 50;
    double tolerance = 1e-7;
};

/// Scores summing to 1. `teleport` (may be empty: uniform) is where the
/// random surfer restarts — the personalization vector, normalized here.
std::vector<double> pagerank(const Csr& csr, std::span<const double> teleport,
                             const PageRankOptions& options = {});

class PageRankJob {
public:
    /// Recomputes when it never ran or more than 1% of edges changed since
    /// the last run. Returns whether it ran.
    bool update(const graph::CodeGraph& graph);

    /// `update` for a caller that has an answer waiting: recomputes when it never ran or
    /// more than 1% of edges changed since `before` (`changes` then), so small changes
    /// that add up do not make the last of them pay. They count for the next `update`.
    bool update_after(const graph::CodeGraph& graph, std::uint64_t before);

    /// Edges `graph` added and removed since it was made.
    static std::uint64_t changes(const graph::CodeGraph& graph) noexcept;

    /// Warm start: the scores of a run a cache saved, over the graph the
    /// CodeGraph was restored into. The next update() counts changes from here.
    void restore(FlatMap<graph::GraphId, float> scores, const graph::CodeGraph& graph);

    /// Raw score of a node (0 for one unknown at the last run).
    float score(graph::GraphId node) const noexcept;
    /// Writes scores into the table's pr_score column by node_id.
    void apply(index::SymbolTable& table) const;
    /// Personalized scores seeded from `seeds`, by node; not cached.
    FlatMap<graph::GraphId, float> personalized(const graph::CodeGraph& graph,
                                                std::span<const graph::GraphId> seeds) const;

    std::uint64_t runs() const noexcept { return runs_; }

private:
    Csr build(const graph::CodeGraph& graph, std::vector<graph::GraphId>& ids) const;

    FlatMap<graph::GraphId, float> scores_;
    std::uint64_t changes_at_last_run_ = 0;
    std::uint64_t runs_ = 0;
    bool ran_ = false;
};

} // namespace ulsp::analysis::rank

#endif // ULSP_ANALYSIS_RANK_PAGERANK_JOB_HPP
