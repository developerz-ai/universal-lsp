#include "index/explore_walk.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace ulsp::indexer {
namespace {

bool dependency_or_structure(analysis::graph::EdgeKind kind) noexcept {
    return kind != analysis::graph::EdgeKind::co_changes;
}

} // namespace

bool container(const analysis::index::SymbolTable& t, analysis::index::Row row) {
    return t.kind[row] == analysis::graph::NodeKind::module;
}

std::unordered_map<std::uint32_t, double>
walk_from(const IndexSnapshot& snap, const std::unordered_map<std::uint32_t, double>& seeds) {
    constexpr double restart = 0.5;
    constexpr int walk_steps = 3; // it stays local to the seeds
    constexpr std::size_t max_spread_edges = 64;
    double total = 0;
    for (const auto& [node, w] : seeds) {
        total += w;
    }
    std::unordered_map<std::uint32_t, double> restart_mass;
    for (const auto& [node, w] : seeds) {
        restart_mass[node] = w / std::max(total, 1e-9);
    }
    std::unordered_map<std::uint32_t, double> x = restart_mass;
    const QueryGraph& g = snap.graph();
    // A namespace, a module or a file contains everything in it: mass that
    // reaches one would spread to unrelated symbols, so it stops there.
    const auto holds_all = [&](std::uint32_t node) {
        const NodeRef& ref = g.ref(node);
        return ref.row == kNoIndex || container(snap.symbols(), ref.row);
    };
    // (node, weight): a candidate edge (`x.size()` → one of 30 `size`s) is
    // worth 1/candidates of a resolved one.
    std::vector<std::pair<std::uint32_t, double>> neighbours; // per-call scratch
    const auto collect = [&](const QueryEdges& edges) {
        for (const QueryEdge& e : edges) {
            if (neighbours.size() == max_spread_edges) {
                return;
            }
            if (dependency_or_structure(e.kind) && !holds_all(e.node)) {
                neighbours.emplace_back(
                    e.node, e.candidates > 1 ? 1.0 / static_cast<double>(e.candidates) : 1.0);
            }
        }
    };
    for (int step = 0; step < walk_steps; ++step) {
        std::unordered_map<std::uint32_t, double> next;
        for (const auto& entry : restart_mass) {
            next[entry.first] += (1.0 - restart) * entry.second;
        }
        for (const auto& entry : x) {
            neighbours.clear();
            if (!holds_all(entry.first)) {
                collect(g.out(entry.first));
                if (neighbours.size() < max_spread_edges) {
                    collect(g.in(entry.first));
                }
            }
            double total_weight = 0;
            for (const auto& [other, w] : neighbours) {
                total_weight += w;
            }
            if (neighbours.empty()) {
                next[entry.first] += restart * entry.second;
                continue;
            }
            // Mass a guess does not carry stays where it is.
            const double unit = restart * entry.second / static_cast<double>(neighbours.size());
            for (const auto& [other, w] : neighbours) {
                next[other] += unit * w;
            }
            next[entry.first] += unit * (static_cast<double>(neighbours.size()) - total_weight);
        }
        x = std::move(next);
    }
    return x;
}

} // namespace ulsp::indexer
