// Personalised PageRank and file communities (slice 13 `map`).
#include "engine/index/repo_map.hpp"

#include "engine/index/reference_sites.hpp"

#include <algorithm>
#include <map>
#include <numeric>
#include <span>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;

} // namespace

std::vector<double> personalized_pagerank(const IndexSnapshot& snap,
                                          const std::vector<std::uint32_t>& focus, int iterations) {
    constexpr double damping = 0.85;
    const QueryGraph& g = snap.graph();
    const std::size_t n = g.size();
    std::vector<double> restart(n, 0.0);
    if (focus.empty()) {
        std::fill(restart.begin(), restart.end(), n == 0 ? 0.0 : 1.0 / static_cast<double>(n));
    } else {
        for (const auto f : focus) {
            restart[f] += 1.0 / static_cast<double>(focus.size());
        }
    }
    // What each node depends on, read from the graph once for all the iterations.
    std::vector<std::uint32_t> uses;
    std::vector<std::size_t> ends;
    ends.reserve(n);
    for (std::uint32_t v = 0; v < n; ++v) {
        for (const auto& e : g.out(v)) {
            if (is_dependency(e.kind)) {
                uses.push_back(e.node);
            }
        }
        ends.push_back(uses.size());
    }
    const auto uses_of = [&](std::uint32_t v) {
        const auto first = v == 0 ? 0 : ends[v - 1];
        return std::span(uses).subspan(first, ends[v] - first);
    };
    std::vector<double> rank = restart;
    std::vector<double> next(n, 0.0);
    for (int it = 0; it < iterations; ++it) {
        double dangling = 0;
        for (std::uint32_t v = 0; v < n; ++v) {
            if (uses_of(v).empty()) {
                dangling += rank[v];
            }
        }
        for (std::uint32_t v = 0; v < n; ++v) {
            next[v] = (1.0 - damping + damping * dangling) * restart[v];
        }
        for (std::uint32_t v = 0; v < n; ++v) {
            if (uses_of(v).empty()) {
                continue;
            }
            const double share = damping * rank[v] / static_cast<double>(uses_of(v).size());
            for (const auto used : uses_of(v)) {
                next[used] += share;
            }
        }
        rank.swap(next);
    }
    return rank;
}

std::vector<std::uint32_t> fan_in(const IndexSnapshot& snap) {
    const QueryGraph& g = snap.graph();
    std::vector<std::uint32_t> out(g.size(), 0);
    // Once for each entity, at the node that stands for it: then the others copy.
    const auto canonical = g.canonicals();
    for (std::uint32_t v = 0; v < g.size(); ++v) {
        if (canonical[v] != v) {
            continue;
        }
        std::vector<std::uint32_t> guesses; // the candidate sets, which are not read
        for (const auto& e : g.entity_in(v, guesses)) {
            out[v] += is_dependency(e.kind) && certain(e) && canonical[e.node] != v ? 1U : 0U;
        }
    }
    for (std::uint32_t v = 0; v < g.size(); ++v) {
        out[v] = out[canonical[v]];
    }
    return out;
}

namespace {

/// Counts by a small number, in a table that is used again for the next count.
class Tally {
public:
    using Count = std::pair<std::uint32_t, std::uint32_t>; // of what, how many

    explicit Tally(std::size_t size) : counts_(size, 0) {}

    void add(std::uint32_t of, std::uint32_t many) {
        if (counts_[of] == 0) {
            met_.push_back(of);
        }
        counts_[of] += many;
    }

    /// What was counted, ascending; the table is empty again.
    std::vector<Count> take() {
        std::ranges::sort(met_);
        std::vector<Count> out;
        out.reserve(met_.size());
        for (const auto of : met_) {
            out.emplace_back(of, std::exchange(counts_[of], 0U));
        }
        met_.clear();
        return out;
    }

private:
    std::vector<std::uint32_t> counts_;
    std::vector<std::uint32_t> met_;
};

} // namespace

std::vector<Community> file_communities(const IndexSnapshot& snap) {
    const QueryGraph& g = snap.graph();
    const std::size_t files = snap.files().size();
    // File-to-file weights from every certain dependency between their nodes, counted in one
    // table for file after file.
    Tally tally(files);
    std::vector<std::vector<Tally::Count>> weight(files);
    for (std::uint32_t f = 0; f < files; ++f) {
        const auto add = [&](std::uint32_t v) {
            for (const auto& edges : {g.out_beside_sets(v), g.in_beside_sets(v)}) {
                for (const auto& e : edges) {
                    if (const auto other = g.ref(e.node).file;
                        is_dependency(e.kind) && certain(e) && other != f) {
                        tally.add(other, 1);
                    }
                }
            }
        };
        if (const auto node = snap.file_node(f); node != kNoIndex) {
            add(node);
        }
        for (const auto row : snap.rows_of_file(f)) {
            add(snap.row_node(row));
        }
        weight[f] = tally.take();
    }
    std::vector<std::uint32_t> label(files);
    std::iota(label.begin(), label.end(), 0U);
    constexpr int rounds = 10;
    for (int round = 0; round < rounds; ++round) {
        bool moved = false;
        for (std::uint32_t f = 0; f < files; ++f) {
            for (const auto& [other, w] : weight[f]) {
                tally.add(label[other], w);
            }
            std::uint32_t best = label[f];
            std::uint32_t best_votes = 0;
            for (const auto& [l, v] : tally.take()) { // ascending: ties go to the smaller label
                if (v > best_votes) {
                    best = l;
                    best_votes = v;
                }
            }
            if (best != label[f]) {
                label[f] = best;
                moved = true;
            }
        }
        if (!moved) {
            break;
        }
    }
    std::map<std::uint32_t, Community> by_label;
    for (std::uint32_t f = 0; f < files; ++f) {
        by_label[label[f]].files.push_back(f);
    }
    for (std::uint32_t f = 0; f < files; ++f) {
        for (const auto& [other, w] : weight[f]) {
            auto& c = by_label[label[f]];
            (label[other] == label[f] ? c.internal_edges : c.external_edges) += w;
        }
    }
    std::vector<Community> out;
    for (auto& [l, c] : by_label) {
        c.internal_edges /= 2;
        std::sort(c.files.begin(), c.files.end(), [&](std::uint32_t a, std::uint32_t b) {
            return snap.files()[a]->path < snap.files()[b]->path;
        });
        out.push_back(std::move(c));
    }
    std::stable_sort(out.begin(), out.end(), [](const Community& a, const Community& b) {
        return a.files.size() > b.files.size();
    });
    return out;
}

} // namespace ulsp::indexer
