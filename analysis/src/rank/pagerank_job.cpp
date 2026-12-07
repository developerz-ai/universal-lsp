#include "analysis/rank/pagerank_job.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace ulsp::analysis::rank {
namespace {

using graph::EdgeKind;

// Edges that confer importance: being called, referenced or imported.
bool ranked(EdgeKind kind) {
    return kind == EdgeKind::calls || kind == EdgeKind::calls_candidate ||
           kind == EdgeKind::references || kind == EdgeKind::references_candidate ||
           kind == EdgeKind::imports;
}

std::uint64_t changes(const graph::CodeGraph& g) {
    const auto& s = g.materializer().stats();
    return s.edges_added + s.edges_removed;
}

} // namespace

std::vector<double> pagerank(const Csr& csr, std::span<const double> teleport,
                             const PageRankOptions& options) {
    const auto n = csr.nodes();
    if (n == 0) {
        return {};
    }
    std::vector<double> restart(n, 1.0 / n);
    if (!teleport.empty()) {
        double sum = 0;
        for (const auto t : teleport) {
            sum += t;
        }
        if (sum > 0) {
            for (std::uint32_t v = 0; v < n; ++v) {
                restart[v] = teleport[v] / sum;
            }
        }
    }
    std::vector<double> rank = restart;
    std::vector<double> next(n);
    const double d = options.damping;
    for (std::uint32_t it = 0; it < options.max_iterations; ++it) {
        // Mass on nodes with no out-edges restarts like the surfer does.
        double dangling = 0;
        for (std::uint32_t v = 0; v < n; ++v) {
            if (csr.out_weight[v] == 0) {
                dangling += rank[v];
            }
        }
        double delta = 0;
        for (std::uint32_t v = 0; v < n; ++v) {
            double pulled = 0;
            for (auto e = csr.in_offsets[v]; e < csr.in_offsets[v + 1]; ++e) {
                const auto u = csr.sources[e];
                pulled += rank[u] * static_cast<double>(csr.weights[e]) /
                          static_cast<double>(csr.out_weight[u]);
            }
            next[v] = (1 - d + d * dangling) * restart[v] + d * pulled;
            delta += std::abs(next[v] - rank[v]);
        }
        rank.swap(next);
        if (delta < options.tolerance) {
            break;
        }
    }
    return rank;
}

Csr PageRankJob::build(const graph::CodeGraph& g, std::vector<graph::GraphId>& ids) const {
    const auto& resolver = g.resolver();
    const auto& sink = g.sink();
    FlatMap<graph::GraphId, std::uint32_t> dense;
    for (resolve::FileId f = 0; f < resolver.file_end(); ++f) {
        if (!resolver.live(f)) {
            continue;
        }
        const auto defs = static_cast<std::uint32_t>(resolver.facts(f).defs.size());
        for (std::uint32_t d = 0; d <= defs; ++d) {
            const auto node = g.materializer().node({f, d == defs ? extract::kNone : d});
            dense.emplace(node, static_cast<std::uint32_t>(ids.size()));
            ids.push_back(node);
        }
    }
    std::vector<std::tuple<std::uint32_t, std::uint32_t, float>> edges;
    for (std::uint32_t u = 0; u < ids.size(); ++u) {
        for (const auto e : sink.out_edges(ids[u])) {
            const auto ends = sink.edge(e);
            if (!ranked(ends.kind)) {
                continue;
            }
            const auto c = sink.edge_candidates(e);
            edges.emplace_back(dense.at(ends.to), u, c == 0 ? 1.0F : 1.0F / static_cast<float>(c));
        }
    }
    std::ranges::sort(edges);
    Csr csr;
    const auto n = static_cast<std::uint32_t>(ids.size());
    csr.in_offsets.assign(n + 1, 0);
    csr.out_weight.assign(n, 0);
    for (const auto& [to, from, w] : edges) {
        ++csr.in_offsets[to + 1];
        csr.sources.push_back(from);
        csr.weights.push_back(w);
        csr.out_weight[from] += w;
    }
    for (std::uint32_t v = 0; v < n; ++v) {
        csr.in_offsets[v + 1] += csr.in_offsets[v];
    }
    return csr;
}

bool PageRankJob::update(const graph::CodeGraph& g) {
    const auto now = changes(g);
    const auto edges = std::max<std::uint64_t>(1, g.sink().edge_count());
    if (ran_ && (now - changes_at_last_run_) * 100 <= edges) {
        return false;
    }
    std::vector<graph::GraphId> ids;
    const auto csr = build(g, ids);
    const auto rank = pagerank(csr, {});
    scores_.clear();
    for (std::size_t i = 0; i < ids.size(); ++i) {
        scores_[ids[i]] = static_cast<float>(rank[i]);
    }
    changes_at_last_run_ = now;
    ran_ = true;
    ++runs_;
    return true;
}

void PageRankJob::restore(FlatMap<graph::GraphId, float> scores, const graph::CodeGraph& g) {
    scores_ = std::move(scores);
    changes_at_last_run_ = changes(g);
    ran_ = true;
}

float PageRankJob::score(graph::GraphId node) const noexcept {
    const auto it = scores_.find(node);
    return it == scores_.end() ? 0.0F : it->second;
}

void PageRankJob::apply(index::SymbolTable& table) const {
    for (index::Row r = 0; r < table.size(); ++r) {
        table.pr_score.set(r, score(table.node_id[r]));
    }
}

FlatMap<graph::GraphId, float>
PageRankJob::personalized(const graph::CodeGraph& g, std::span<const graph::GraphId> seeds) const {
    std::vector<graph::GraphId> ids;
    const auto csr = build(g, ids);
    std::vector<double> teleport(ids.size(), 0.0);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (std::ranges::find(seeds, ids[i]) != seeds.end()) {
            teleport[i] = 1.0;
        }
    }
    const auto rank = pagerank(csr, teleport);
    FlatMap<graph::GraphId, float> out;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        out[ids[i]] = static_cast<float>(rank[i]);
    }
    return out;
}

} // namespace ulsp::analysis::rank
