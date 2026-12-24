// Dependency paths over the snapshot's graph: the best one (Dijkstra over
// uncertain hops, then hops) and the k best loopless ones within a hop limit
// (a bounded first walk, then Yen's deviations: none leaves the limit's
// neighbourhood, each polls for cancellation; walks beyond the limit only
// explain the answer, afterwards). Certain edges only unless asked: a guess never
// silently routes.
#include "engine/index/queries.hpp"

#include <algorithm>
#include <functional>
#include <limits>
#include <queue>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;

namespace {

/// Polls `stop` at the start of a walk and every `every` steps of it.
struct Halt {
    const std::function<bool()>* stop = nullptr;
    std::size_t steps = 0;
    bool stopped = false;

    static constexpr std::size_t every = 1024;

    bool poll() {
        if (stop != nullptr && *stop && steps++ % every == 0 && (*stop)()) {
            stopped = true;
        }
        return stopped;
    }
};

/// `RouteEnds::nodes` as a set, asked once a step.
std::vector<bool> marked(const QueryGraph& g, const RouteEnds& ends) {
    std::vector<bool> out(g.size(), false);
    for (const auto n : ends.nodes) {
        out[n] = true;
    }
    return out;
}

/// What a spur search (Yen) may not use: these first hops, and the `blocked`
/// nodes anywhere.
struct Detour {
    std::span<const std::uint32_t> banned_first;
    const std::vector<bool>* blocked = nullptr;

    bool bars(bool first, std::uint32_t next) const {
        return (blocked != nullptr && (*blocked)[next]) ||
               (first && std::ranges::find(banned_first, next) != banned_first.end());
    }
};

/// What a walk minimises first; the other breaks ties.
enum class Order : std::uint8_t {
    guesses_first, // the answer: fewest uncertain hops, then fewest hops
    hops_first,    // the shortest: fewest hops, then fewest uncertain hops
};

/// Dijkstra over (uncertain hops, hops), lexicographic in `order`; uncertain edges only
/// when `allow_uncertain`. `halt.stopped` set: no answer, the walk was cut.
std::optional<DependencyPath> best_path(const QueryGraph& g, const RouteEnds& from,
                                        const std::vector<bool>& to, bool allow_uncertain,
                                        Halt& halt, Order order = Order::guesses_first) {
    using Cost = std::pair<std::uint32_t, std::uint32_t>; // in `order`: what it minimises first
    const bool hops_first = order == Order::hops_first;
    constexpr Cost unreached{std::numeric_limits<std::uint32_t>::max(),
                             std::numeric_limits<std::uint32_t>::max()};
    std::vector<Cost> cost(g.size(), unreached);
    std::vector<std::uint32_t> prev(g.size(), kNoIndex);
    std::vector<QueryEdge> via(g.size());
    using Item = std::pair<Cost, std::uint32_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    halt.steps = 0; // every walk polls as it starts
    for (const auto n : from.nodes) {
        cost[n] = {0, 0};
        queue.push({cost[n], n});
    }
    std::optional<std::uint32_t> end;
    while (!queue.empty()) {
        if (halt.poll()) {
            return std::nullopt;
        }
        const auto [c, n] = queue.top();
        queue.pop();
        if (c != cost[n]) {
            continue; // stale
        }
        if (to[n]) {
            end = n;
            break;
        }
        for (const QueryEdge& e : g.steps(n)) {
            // Structure forward (file -> its definitions) is a legal hop on a path.
            if (e.kind == EdgeKind::co_changes) {
                continue;
            }
            const bool sure = certain(e);
            if (!sure && !allow_uncertain) {
                continue;
            }
            const std::uint32_t guess = sure ? 0U : 1U;
            const Cost next = hops_first ? Cost{c.first + 1, c.second + guess}
                                         : Cost{c.first + guess, c.second + 1};
            if (next < cost[e.node]) {
                cost[e.node] = next;
                prev[e.node] = n;
                via[e.node] = e;
                queue.push({next, e.node});
            }
        }
    }
    if (!end) {
        return std::nullopt;
    }
    DependencyPath path;
    path.uncertain = hops_first ? cost[*end].second : cost[*end].first;
    std::uint32_t n = *end;
    for (; prev[n] != kNoIndex; n = prev[n]) {
        path.nodes.push_back(n);
        path.edges.push_back(via[n]);
    }
    path.nodes.push_back(n); // where it started: nothing improves on its cost, so no `prev`
    std::reverse(path.nodes.begin(), path.nodes.end());
    std::reverse(path.edges.begin(), path.edges.end());
    return path;
}

/// Per-node state of bounded_path, reused across the spur searches of one
/// answer: only the entries a search touched are reset.
struct Scratch {
    explicit Scratch(std::size_t nodes) : fewest(nodes, unreached) {}

    static constexpr std::uint32_t unreached = std::numeric_limits<std::uint32_t>::max();

    /// The fewest hops among the labels settled at a node.
    std::vector<std::uint32_t> fewest;
    std::vector<std::uint32_t> touched;
    /// The fewest uncertain hops queued per (node, hops): a second arrival
    /// that is no better queues nothing, so a node many callers share costs
    /// one label per hop count, not one per caller.
    std::unordered_map<std::uint64_t, std::uint32_t> queued;
    /// Labels queued, all walks of the answer.
    std::size_t labels = 0;

    /// True when a label of `uncertain` at (`node`, `hops`) is worth queueing.
    bool improves(std::uint32_t node, std::uint32_t hops, std::uint32_t uncertain) {
        const auto [it, fresh] = queued.try_emplace((std::uint64_t{node} << 32U) | hops, uncertain);
        if (!fresh && it->second <= uncertain) {
            return false;
        }
        it->second = uncertain;
        return true;
    }

    void reset() {
        for (const auto n : touched) {
            fewest[n] = unreached;
        }
        touched.clear();
        queued.clear();
    }
};

/// best_path within `max_hops` hops and `detour`, exactly: the path with the
/// fewest uncertain hops among those that fit, then the shortest. A node may
/// be settled more than once — by a label with more uncertain hops but fewer
/// hops than every earlier one, the only kind that can still finish in time —
/// so the walk never leaves the `max_hops` neighbourhood of `from`.
std::optional<DependencyPath> bounded_path(const QueryGraph& g, const RouteEnds& from,
                                           const std::vector<bool>& to, bool allow_uncertain,
                                           std::uint32_t max_hops, const Detour& detour,
                                           Scratch& scratch, Halt& halt) {
    using Cost = std::pair<std::uint32_t, std::uint32_t>; // uncertain hops, hops

    struct Label {
        Cost cost;
        std::uint32_t node = 0;
        std::uint32_t prev = 0; // label index
        QueryEdge via;
    };

    std::vector<Label> labels;
    using Item = std::tuple<Cost, std::uint32_t, std::uint32_t>; // cost, node, label
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    for (const auto n : from.nodes) {
        const auto at = static_cast<std::uint32_t>(labels.size());
        labels.push_back({{0, 0}, n, at, {}}); // its own `prev`: where a route starts
        queue.emplace(Cost{0, 0}, n, at);
    }
    halt.steps = 0; // every walk polls as it starts
    std::optional<DependencyPath> found;
    while (!queue.empty() && !halt.poll()) {
        const auto [c, n, at] = queue.top();
        queue.pop();
        if (c.second >= scratch.fewest[n]) {
            continue; // an earlier label got here with no more guesses and no more hops
        }
        if (scratch.fewest[n] == Scratch::unreached) {
            scratch.touched.push_back(n);
        }
        scratch.fewest[n] = c.second;
        if (to[n]) {
            found.emplace();
            found->uncertain = c.first;
            std::uint32_t l = at;
            for (; labels[l].prev != l; l = labels[l].prev) {
                found->nodes.push_back(labels[l].node);
                found->edges.push_back(labels[l].via);
            }
            found->nodes.push_back(labels[l].node);
            std::reverse(found->nodes.begin(), found->nodes.end());
            std::reverse(found->edges.begin(), found->edges.end());
            break;
        }
        if (c.second == max_hops) {
            continue;
        }
        for (const QueryEdge& e : g.steps(n)) {
            if (e.kind == EdgeKind::co_changes) {
                continue;
            }
            const bool sure = certain(e);
            if ((!sure && !allow_uncertain) || detour.bars(c.second == 0, e.node) ||
                c.second + 1 >= scratch.fewest[e.node]) {
                continue;
            }
            const Cost next{c.first + (sure ? 0U : 1U), c.second + 1};
            if (!scratch.improves(e.node, next.second, next.first)) {
                continue;
            }
            ++scratch.labels;
            labels.push_back({next, e.node, at, e});
            queue.emplace(next, e.node, static_cast<std::uint32_t>(labels.size() - 1));
        }
    }
    scratch.reset();
    return halt.stopped ? std::nullopt : found;
}

} // namespace

RouteEnds::RouteEnds(const IndexSnapshot& snap, const std::vector<Row>& rows) {
    for (const Row row : rows) {
        const auto node = snap.graph().canonical(snap.row_node(row));
        if (std::ranges::find(nodes, node) == nodes.end()) {
            nodes.push_back(node);
        }
    }
}

PathResult dependency_path(const IndexSnapshot& snap, const RouteEnds& from, const RouteEnds& to,
                           bool allow_heuristic) {
    const QueryGraph& g = snap.graph();
    const auto goal = marked(g, to);
    PathResult result;
    Halt never;
    result.path = best_path(g, from, goal, allow_heuristic, never);
    if (!result.path && !allow_heuristic) {
        result.uncertain_exists = best_path(g, from, goal, true, never).has_value();
    }
    return result;
}

namespace {

/// What lies beyond the hop limit, looked at only after the bounded search
/// has answered. Nothing fits: the shortest route of any length, by hops —
/// not the answer's order, which with guesses allowed prefers a longer route
/// that guesses less. The best that fits guesses: the route that guesses
/// least, when it is too long. Cut by the stop, it leaves `unexplained` and
/// takes nothing back.
void explain(const QueryGraph& g, const RouteEnds& from, const std::vector<bool>& to,
             bool allow_heuristic, std::uint32_t max_hops, const std::function<bool()>& stop,
             PathsResult& result) {
    Halt halt{&stop};
    if (result.paths.empty()) {
        auto shortest = best_path(g, from, to, allow_heuristic, halt, Order::hops_first);
        const bool guessed = !halt.stopped && !shortest && !allow_heuristic &&
                             best_path(g, from, to, true, halt).has_value();
        if (!halt.stopped) {
            result.shortest_beyond = std::move(shortest);
            result.uncertain_exists = guessed;
        }
    } else {
        auto fewer = best_path(g, from, to, allow_heuristic, halt);
        if (!halt.stopped && fewer && fewer->edges.size() > max_hops) {
            result.fewer_guesses_beyond = std::move(fewer);
        }
    }
    result.unexplained = halt.stopped;
}

} // namespace

PathsResult dependency_paths(const IndexSnapshot& snap, const RouteEnds& from, const RouteEnds& to,
                             bool allow_heuristic, std::size_t k, std::uint32_t max_hops,
                             const std::function<bool()>& stop) {
    const QueryGraph& g = snap.graph();
    const auto goal = marked(g, to);
    PathsResult result;
    Halt halt{&stop};
    if (k <= 1) { // dependency_path's answer, cancellable
        auto best = best_path(g, from, goal, allow_heuristic, halt);
        if (halt.stopped) {
            result.truncated = true;
            return result;
        }
        if (!best) {
            // The answer is settled: no path. Whether a guessed one exists is
            // an explanation, and a cut there takes nothing back.
            if (!allow_heuristic) {
                Halt probe{&stop};
                const bool guessed = best_path(g, from, goal, true, probe).has_value();
                result.unexplained = probe.stopped;
                result.uncertain_exists = !probe.stopped && guessed;
            }
            return result;
        }
        if (best->edges.size() <= max_hops) {
            result.paths.push_back(std::move(*best));
            return result;
        }
        if (!allow_heuristic) {
            // Certain edges only: the best path is the shortest, so none fits.
            result.shortest_beyond = std::move(best);
            return result;
        }
        // With guesses the best path guesses least and may be the longer one:
        // a route that guesses more can still fit. Search for it, bounded.
    }
    // Routes first, and only within the limit: a deadline is spent on what
    // can be shown. What lies beyond is looked at afterwards (explain).
    Scratch scratch(g.size());
    const auto cut = [&] {
        result.truncated = halt.stopped;
        result.labels = scratch.labels;
        return halt.stopped;
    };
    auto first = bounded_path(g, from, goal, allow_heuristic, max_hops, {}, scratch, halt);
    if (cut()) {
        return result;
    }
    if (!first) {
        explain(g, from, goal, allow_heuristic, max_hops, stop, result);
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
    const auto offer = [&](DependencyPath path) {
        if (std::ranges::none_of(pool, same_nodes(path))) {
            pool.push_back(std::move(path));
        }
    };
    const std::vector<bool> starts = marked(g, from);
    std::vector<bool> blocked = starts; // a route enters no start, its own included
    while (result.paths.size() < k) {
        const DependencyPath last = result.paths.back();
        // The best route from the starts no returned path has.
        RouteEnds unused = from;
        std::erase_if(unused.nodes, [&](std::uint32_t n) {
            return std::ranges::any_of(
                result.paths, [n](const DependencyPath& p) { return p.nodes.front() == n; });
        });
        if (!unused.nodes.empty()) {
            auto other = bounded_path(g, unused, goal, allow_heuristic, max_hops, {{}, &blocked},
                                      scratch, halt);
            if (cut()) {
                return result;
            }
            if (other) {
                offer(std::move(*other));
            }
        }
        // Deviate from `last` at each of its nodes: keep its start up to the
        // spur, leave the spur by a hop no returned path with that start took,
        // and finish within the hops the start left over.
        for (std::size_t j = 0; j + 1 < last.nodes.size(); ++j) {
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
            const auto tail = bounded_path(g, last.nodes[j], goal, allow_heuristic,
                                           max_hops - static_cast<std::uint32_t>(j),
                                           {banned, &blocked}, scratch, halt);
            if (cut()) {
                return result;
            }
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
            offer(std::move(whole));
        }
        for (const auto n : last.nodes) {
            blocked[n] = starts[n];
        }
        const auto best = std::ranges::min_element(pool, better);
        if (best == pool.end()) {
            break;
        }
        result.paths.push_back(std::move(*best));
        pool.erase(best);
    }
    cut();
    if (result.paths.front().uncertain != 0) {
        // The best that fits guesses: a route that guesses less may be longer.
        explain(g, from, goal, allow_heuristic, max_hops, stop, result);
    }
    return result;
}

} // namespace ulsp::indexer
