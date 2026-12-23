#include "analysis/rank/pagerank_job.hpp"

#include <algorithm>
#include <cmath>

namespace ulsp::analysis::rank {
namespace {

using graph::EdgeKind;

// Edges that confer importance: being called, referenced or imported.
bool ranked(EdgeKind kind) {
    return kind == EdgeKind::calls || kind == EdgeKind::calls_candidate ||
           kind == EdgeKind::references || kind == EdgeKind::references_candidate ||
           kind == EdgeKind::imports;
}

/// More than 1% of the edges changed.
bool enough(std::uint64_t changed, const graph::CodeGraph& g) {
    return changed * 100 > std::max<std::uint64_t>(1, g.sink().edge_count());
}

} // namespace

std::uint64_t PageRankJob::changes(const graph::CodeGraph& g) noexcept {
    const auto& s = g.materializer().stats();
    return s.edges_added + s.edges_removed;
}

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
    std::vector<double> pushed(n);
    std::vector<std::uint32_t> dangling_nodes;
    for (std::uint32_t v = 0; v < n; ++v) {
        if (csr.out_weight[v] == 0) {
            dangling_nodes.push_back(v);
        }
    }
    const double d = options.damping;
    for (std::uint32_t it = 0; it < options.max_iterations; ++it) {
        // Mass on nodes with no out-edges restarts like the surfer does.
        double dangling = 0;
        for (const auto v : dangling_nodes) {
            dangling += rank[v];
        }
        // Nodes in ascending order: a target adds up what it receives in
        // source order, the same on every run.
        std::ranges::fill(pushed, 0.0);
        for (std::uint32_t u = 0; u < n; ++u) {
            const auto first = csr.out_offsets[u];
            const auto last = csr.out_offsets[u + 1];
            if (first == last) {
                continue;
            }
            // One division per node, not one per edge.
            const double share = rank[u] / static_cast<double>(csr.out_weight[u]);
            for (auto e = first; e < last; ++e) {
                pushed[csr.targets[e]] += share * static_cast<double>(csr.weights[e]);
            }
        }
        const double base = 1 - d + d * dangling;
        double delta = 0;
        for (std::uint32_t v = 0; v < n; ++v) {
            const double next = base * restart[v] + d * pushed[v];
            delta += std::abs(next - rank[v]);
            rank[v] = next;
        }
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
        const auto defs = static_cast<std::uint32_t>(resolver.surface(f).defs.size());
        for (std::uint32_t d = 0; d <= defs; ++d) {
            const auto node = g.materializer().node({f, d == defs ? extract::kNone : d});
            dense.emplace(node, static_cast<std::uint32_t>(ids.size()));
            ids.push_back(node);
        }
    }

    // Calls land on a C/C++ declaration: what they confer is its definition's
    // too. (declaration, definition), sorted.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> defined;
    for (resolve::FileId f = 0; f < resolver.file_end(); ++f) {
        if (!resolver.live(f)) {
            continue;
        }
        for (const auto& e : resolver.edges(f)) {
            if (e.kind == EdgeKind::defines) {
                defined.emplace_back(dense.at(g.materializer().node(e.to)),
                                     dense.at(g.materializer().node({f, e.from_def})));
            }
        }
    }
    std::ranges::sort(defined);

    // Sorted per node, never all at once: see Csr.
    const auto n = static_cast<std::uint32_t>(ids.size());

    struct Out {
        std::uint32_t to = 0;
        float weight = 0;
    };

    std::vector<Out> out;
    Csr csr;
    csr.out_offsets.assign(n + 1, 0);
    csr.out_weight.assign(n, 0);
    for (std::uint32_t u = 0; u < n; ++u) {
        out.clear();
        for (const auto e : sink.out_edges(ids[u])) {
            const auto ends = sink.edge(e);
            if (!ranked(ends.kind)) {
                continue;
            }
            const auto c = ends.candidates;
            out.push_back({dense.at(ends.to), c == 0 ? 1.0F : 1.0F / static_cast<float>(c)});
        }
        for (const auto& [from, to] : std::ranges::equal_range(
                 defined, u, {}, &std::pair<std::uint32_t, std::uint32_t>::first)) {
            out.push_back({to, 1.0F});
        }
        std::ranges::sort(out, [](const Out& a, const Out& b) {
            return a.to != b.to ? a.to < b.to : a.weight < b.weight;
        });
        for (const auto& edge : out) {
            csr.targets.push_back(edge.to);
            csr.weights.push_back(edge.weight);
            csr.out_weight[u] += edge.weight;
        }
        csr.out_offsets[u + 1] = static_cast<std::uint32_t>(csr.targets.size());
    }
    return csr;
}

bool PageRankJob::update(const graph::CodeGraph& g) {
    const auto now = changes(g);
    if (ran_ && !enough(now - changes_at_last_run_, g)) {
        return false;
    }
    std::vector<graph::GraphId> ids;
    const auto csr = build(g, ids);
    const auto rank = pagerank(csr, {});
    scores_.clear();
    scores_.reserve(ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i) {
        scores_[ids[i]] = static_cast<float>(rank[i]);
    }
    changes_at_last_run_ = now;
    ran_ = true;
    ++runs_;
    return true;
}

bool PageRankJob::update_after(const graph::CodeGraph& g, std::uint64_t before) {
    return (!ran_ || enough(changes(g) - before, g)) && update(g);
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
    const FlatSet<graph::GraphId> seeded(seeds.begin(), seeds.end());
    std::vector<double> teleport(ids.size(), 0.0);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (seeded.contains(ids[i])) {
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
