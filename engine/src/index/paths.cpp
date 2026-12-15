// Dependency paths over the snapshot's graph: the best one (Dijkstra over
// uncertain hops, then hops) and the k best loopless ones (Yen's deviations
// from it). Certain edges only unless asked: a guess never silently routes.
#include "engine/index/queries.hpp"

#include <algorithm>
#include <limits>
#include <queue>
#include <span>
#include <tuple>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;

namespace {

/// What a spur search (Yen) may not use: these first hops out of `from`, and
/// the `blocked` nodes anywhere.
struct Detour {
    std::span<const std::uint32_t> banned_first;
    const std::vector<bool>* blocked = nullptr;

    bool bars(std::uint32_t from, std::uint32_t at, std::uint32_t next) const {
        return (blocked != nullptr && (*blocked)[next]) ||
               (at == from && std::ranges::find(banned_first, next) != banned_first.end());
    }
};

/// Dijkstra over (uncertain hops, hops), lexicographic; uncertain edges only
/// when `allow_uncertain`.
std::optional<DependencyPath> best_path(const QueryGraph& g, std::uint32_t from, std::uint32_t to,
                                        bool allow_uncertain, const Detour& detour = {}) {
    using Cost = std::pair<std::uint32_t, std::uint32_t>; // uncertain hops, hops
    constexpr Cost unreached{std::numeric_limits<std::uint32_t>::max(),
                             std::numeric_limits<std::uint32_t>::max()};
    std::vector<Cost> cost(g.size(), unreached);
    std::vector<std::uint32_t> prev(g.size(), kNoIndex);
    std::vector<QueryEdge> via(g.size());
    using Item = std::pair<Cost, std::uint32_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    cost[from] = {0, 0};
    queue.push({cost[from], from});
    while (!queue.empty()) {
        const auto [c, n] = queue.top();
        queue.pop();
        if (c != cost[n]) {
            continue; // stale
        }
        if (n == to) {
            break;
        }
        for (const QueryEdge& e : g.out(n)) {
            // Structure forward (file -> its definitions) is a legal hop on a path.
            if (e.kind == EdgeKind::co_changes) {
                continue;
            }
            const bool sure = certain(e);
            if ((!sure && !allow_uncertain) || detour.bars(from, n, e.node)) {
                continue;
            }
            const Cost next{c.first + (sure ? 0U : 1U), c.second + 1};
            if (next < cost[e.node]) {
                cost[e.node] = next;
                prev[e.node] = n;
                via[e.node] = e;
                queue.push({next, e.node});
            }
        }
    }
    if (cost[to] == unreached) {
        return std::nullopt;
    }
    DependencyPath path;
    path.uncertain = cost[to].first;
    for (std::uint32_t n = to; n != from; n = prev[n]) {
        path.nodes.push_back(n);
        path.edges.push_back(via[n]);
    }
    path.nodes.push_back(from);
    std::reverse(path.nodes.begin(), path.nodes.end());
    std::reverse(path.edges.begin(), path.edges.end());
    return path;
}

} // namespace

PathResult dependency_path(const IndexSnapshot& snap, std::uint32_t from, std::uint32_t to,
                           bool allow_heuristic) {
    const QueryGraph& g = snap.graph();
    PathResult result;
    result.path = best_path(g, from, to, allow_heuristic);
    if (!result.path && !allow_heuristic) {
        result.uncertain_exists = best_path(g, from, to, true).has_value();
    }
    return result;
}

PathsResult dependency_paths(const IndexSnapshot& snap, std::uint32_t from, std::uint32_t to,
                             bool allow_heuristic, std::size_t k,
                             const std::function<bool()>& stop) {
    const QueryGraph& g = snap.graph();
    PathsResult result;
    auto first = best_path(g, from, to, allow_heuristic);
    if (!first) {
        result.uncertain_exists = !allow_heuristic && best_path(g, from, to, true).has_value();
        return result;
    }
    result.paths.push_back(std::move(*first));
    const auto better = [](const DependencyPath& a, const DependencyPath& b) {
        return std::forward_as_tuple(a.uncertain, a.edges.size(), a.nodes) <
               std::forward_as_tuple(b.uncertain, b.edges.size(), b.nodes);
    };
    const auto same_nodes = [](const DependencyPath& a) {
        return [&a](const DependencyPath& b) { return a.nodes == b.nodes; };
    };
    std::vector<DependencyPath> pool; // deviations found, not yet returned
    std::vector<bool> blocked(g.size(), false);
    while (result.paths.size() < k) {
        const DependencyPath last = result.paths.back();
        // Deviate from `last` at each of its nodes: keep its start up to the
        // spur, leave the spur by a hop no returned path with that start took.
        for (std::size_t j = 0; j + 1 < last.nodes.size(); ++j) {
            if (stop && stop()) {
                result.truncated = true;
                return result;
            }
            if (j != 0) {
                blocked[last.nodes[j - 1]] = true; // loopless: never back into the start
            }
            const auto root_end = last.nodes.begin() + static_cast<std::ptrdiff_t>(j) + 1;
            std::vector<std::uint32_t> banned;
            for (const auto& p : result.paths) {
                if (p.nodes.size() > j + 1 &&
                    std::equal(last.nodes.begin(), root_end, p.nodes.begin())) {
                    banned.push_back(p.nodes[j + 1]);
                }
            }
            const auto tail = best_path(g, last.nodes[j], to, allow_heuristic, {banned, &blocked});
            if (!tail) {
                continue;
            }
            DependencyPath whole;
            whole.nodes.assign(last.nodes.begin(), root_end - 1);
            whole.edges.assign(last.edges.begin(),
                               last.edges.begin() + static_cast<std::ptrdiff_t>(j));
            whole.nodes.insert(whole.nodes.end(), tail->nodes.begin(), tail->nodes.end());
            whole.edges.insert(whole.edges.end(), tail->edges.begin(), tail->edges.end());
            whole.uncertain = static_cast<std::size_t>(
                std::ranges::count_if(whole.edges, [](const QueryEdge& e) { return !certain(e); }));
            if (std::ranges::none_of(pool, same_nodes(whole))) {
                pool.push_back(std::move(whole));
            }
        }
        for (const auto n : last.nodes) {
            blocked[n] = false;
        }
        const auto best = std::ranges::min_element(pool, better);
        if (best == pool.end()) {
            break;
        }
        result.paths.push_back(std::move(*best));
        pool.erase(best);
    }
    return result;
}

} // namespace ulsp::indexer
