// Walk-shaped queries over the snapshot's CSR: impact (reverse dependency
// BFS), dependency paths (forward BFS), import cycles (Tarjan), and the
// diff/file seeding that turns "these lines changed" into graph nodes.
#include "analysis/index/symbol_table.hpp"
#include "engine/index/queries.hpp"

#include <algorithm>
#include <charconv>
#include <deque>
#include <limits>
#include <queue>
#include <set>
#include <tuple>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::Provenance;

/// Edges a change propagates along. `contains` is structure, not
/// dependency; `co_changes` is history, not code.
bool dependency(EdgeKind kind) noexcept {
    return kind != EdgeKind::contains && kind != EdgeKind::co_changes;
}

bool is_test_path(std::string_view path) {
    return (analysis::index::path_flags(path) & analysis::index::symbol_flags::test) != 0;
}

std::uint32_t parse_number(std::string_view text) {
    std::uint32_t value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

std::string strip_prefix(std::string_view path) {
    if (path.starts_with("a/") || path.starts_with("b/")) {
        path.remove_prefix(2);
    }
    const auto tab = path.find('\t'); // `+++ b/x\t2024-...` from some diff tools
    return std::string(path.substr(0, tab));
}

/// Breadth-first over in-edges from `seeds`. `certain_only`: an edge that
/// is not certain is not followed; the nodes only such edges reach are
/// counted in `uncertain`.
void reverse_walk(const QueryGraph& g, const std::vector<std::uint32_t>& seeds, std::uint32_t depth,
                  std::size_t limit, bool certain_only, Impact& out) {
    std::vector<std::uint32_t> seen(g.size(), kNoIndex);
    std::deque<std::uint32_t> queue;
    std::set<std::uint32_t> guessed;
    for (const auto s : seeds) {
        seen[s] = 0;
        queue.push_back(s);
    }
    while (!queue.empty()) {
        const std::uint32_t n = queue.front();
        queue.pop_front();
        for (const QueryEdge& e : g.in(n)) {
            if (!dependency(e.kind) || seen[e.node] != kNoIndex) {
                continue;
            }
            if (certain_only && !certain(e)) {
                if (seen[n] < depth) {
                    guessed.insert(e.node);
                }
                continue;
            }
            if (seen[n] == depth) {
                out.truncated = true; // deeper dependents exist; this node's walk ends
                break;
            }
            if (out.items.size() == limit) {
                out.truncated = true;
                queue.clear();
                break;
            }
            seen[e.node] = seen[n] + 1;
            out.items.push_back({e.node, seen[e.node], e.kind, false});
            queue.push_back(e.node);
        }
    }
    out.uncertain = static_cast<std::size_t>(
        std::ranges::count_if(guessed, [&](std::uint32_t n) { return seen[n] == kNoIndex; }));
}

} // namespace

Impact impact(const IndexSnapshot& snap, std::vector<std::uint32_t> seeds, std::uint32_t depth,
              std::size_t limit, bool allow_heuristic) {
    const QueryGraph& g = snap.graph();
    Impact out;
    std::sort(seeds.begin(), seeds.end());
    seeds.erase(std::unique(seeds.begin(), seeds.end()), seeds.end());
    out.seeds = seeds;
    reverse_walk(g, seeds, depth, limit, true, out);
    if (allow_heuristic && out.items.size() >= limit) {
        // The certain walk filled the limit, so the merge below cannot decide
        // whether a heuristic-dependent was dropped. Probe for one without
        // changing the result: a single slot is enough to detect it.
        Impact probe;
        reverse_walk(g, seeds, depth, limit + 1, false, probe);
        std::vector<bool> proven(g.size(), false);
        for (const auto& item : out.items) {
            proven[item.node] = true;
        }
        for (const auto& item : probe.items) {
            if (!proven[item.node]) {
                out.truncated = true;
                break;
            }
        }
        out.uncertain = 0;
    } else if (allow_heuristic) {
        // A dependent a certain route reaches keeps that route's depth and
        // edge; the wider walk adds only the ones no certain route reaches.
        // The certain walk ended under the limit, so it holds every certain
        // dependent within the depth: `limit` more from the wider walk is enough.
        Impact wide;
        reverse_walk(g, seeds, depth, limit + out.items.size(), false, wide);
        std::vector<bool> proven(g.size(), false);
        for (const auto& item : out.items) {
            proven[item.node] = true;
        }
        for (auto item : wide.items) {
            if (proven[item.node]) {
                continue;
            }
            if (out.items.size() == limit) {
                out.truncated = true;
                break;
            }
            item.heuristic = true;
            out.items.push_back(item);
        }
        // The wider walk covers every certain dependent too, so its flag is
        // the merged result's flag. Keeping the certain walk's flag here would
        // report truncation after a complete wider walk.
        out.truncated = wide.truncated;
        out.uncertain = 0;
    }
    std::vector<std::tuple<std::uint32_t, std::string, std::uint32_t, std::size_t>> order;
    for (std::size_t i = 0; i < out.items.size(); ++i) {
        const NodeView v = view(snap, out.items[i].node);
        order.emplace_back(out.items[i].depth, v.path, v.line, i);
    }
    std::sort(order.begin(), order.end());
    std::vector<ImpactItem> sorted;
    sorted.reserve(order.size());
    for (const auto& o : order) {
        sorted.push_back(out.items[std::get<3>(o)]);
    }
    out.items = std::move(sorted);

    std::set<std::string> files;
    std::set<std::string> tests;
    const auto note = [&](std::uint32_t node) {
        const NodeView v = view(snap, node);
        files.insert(v.path);
        if (is_test_path(v.path) || v.kind == "test") {
            tests.insert(v.path);
        }
    };
    for (const auto s : out.seeds) {
        note(s);
    }
    for (const auto& item : out.items) {
        note(item.node);
    }
    out.files.assign(files.begin(), files.end());
    out.tests.assign(tests.begin(), tests.end());
    return out;
}

std::map<std::string, std::vector<std::pair<std::uint32_t, std::uint32_t>>>
parse_unified_diff(std::string_view diff) {
    std::map<std::string, std::vector<std::pair<std::uint32_t, std::uint32_t>>> out;
    std::string old_path;
    std::string current;
    while (!diff.empty()) {
        const auto nl = diff.find('\n');
        std::string_view line = diff.substr(0, nl);
        diff.remove_prefix(nl == std::string_view::npos ? diff.size() : nl + 1);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (line.starts_with("--- ")) {
            old_path = line.substr(4) == "/dev/null" ? std::string() : strip_prefix(line.substr(4));
        } else if (line.starts_with("+++ ")) {
            if (line.substr(4) == "/dev/null") { // deleted: the whole old file changed
                current.clear();
                if (!old_path.empty()) {
                    out[old_path].emplace_back(0, 0);
                }
            } else {
                current = strip_prefix(line.substr(4));
                out[current]; // a file with no hunks (mode change, binary) still counts
            }
        } else if (line.starts_with("@@ ") && !current.empty()) {
            const auto plus = line.find(" +");
            if (plus == std::string_view::npos) {
                continue;
            }
            std::string_view spec = line.substr(plus + 2);
            spec = spec.substr(0, spec.find(' '));
            const auto comma = spec.find(',');
            const std::uint32_t start = parse_number(spec.substr(0, comma));
            const std::uint32_t count =
                comma == std::string_view::npos ? 1 : parse_number(spec.substr(comma + 1));
            const std::uint32_t first = std::max<std::uint32_t>(start, 1);
            out[current].emplace_back(first, count == 0 ? first : start + count - 1);
        }
    }
    return out;
}

std::vector<std::uint32_t> seeds_for_files(const IndexSnapshot& snap,
                                           const std::vector<std::string>& paths,
                                           std::vector<std::string>& unknown) {
    std::vector<std::uint32_t> seeds;
    for (const std::string& path : paths) {
        const auto file = snap.file_index(path);
        if (!file || snap.file_node(*file) == kNoIndex) {
            unknown.push_back(path);
            continue;
        }
        seeds.push_back(snap.file_node(*file));
        for (const Row r : snap.rows_of_file(*file)) {
            seeds.push_back(snap.row_node(r));
        }
    }
    return seeds;
}

std::vector<std::uint32_t> seeds_for_changes(
    const IndexSnapshot& snap,
    const std::map<std::string, std::vector<std::pair<std::uint32_t, std::uint32_t>>>& changes,
    std::vector<std::string>& unknown) {
    const auto& t = snap.symbols();
    std::vector<std::uint32_t> seeds;
    for (const auto& [path, ranges] : changes) {
        const auto file = snap.file_index(path);
        const bool whole = ranges.empty() || std::any_of(ranges.begin(), ranges.end(),
                                                         [](auto r) { return r.first == 0; });
        if (whole || !file) {
            auto more = seeds_for_files(snap, {path}, unknown);
            seeds.insert(seeds.end(), more.begin(), more.end());
            continue;
        }
        std::set<Row> hit;
        for (const Row r : snap.rows_of_file(*file)) {
            for (const auto& [first, last] : ranges) {
                if (t.start_line[r] + 1 <= last && first <= t.end_line[r] + 1) {
                    hit.insert(r);
                }
            }
        }
        std::set<Row> enclosing;
        for (const Row r : hit) {
            for (Row p = t.parent[r]; p != analysis::index::SymbolTable::kNoRow; p = t.parent[p]) {
                enclosing.insert(p);
            }
        }
        bool any = false;
        for (const Row r : hit) {
            if (!enclosing.contains(r)) {
                seeds.push_back(snap.row_node(r));
                any = true;
            }
        }
        if (!any && snap.file_node(*file) != kNoIndex) {
            seeds.push_back(snap.file_node(*file)); // top-level code between definitions
        }
    }
    return seeds;
}

bool certain(const QueryEdge& edge) noexcept {
    return edge.candidates == 0 && !analysis::graph::is_candidate(edge.kind) &&
           (edge.provenance == Provenance::resolved || edge.provenance == Provenance::name_unique);
}

namespace {

/// Dijkstra over (uncertain hops, hops), lexicographic; uncertain edges only
/// when `allow_uncertain`.
std::optional<DependencyPath> best_path(const QueryGraph& g, std::uint32_t from, std::uint32_t to,
                                        bool allow_uncertain) {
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
            if (!sure && !allow_uncertain) {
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

std::vector<std::vector<std::string>> import_cycles(const IndexSnapshot& snap) {
    const QueryGraph& g = snap.graph();
    // Tarjan's SCC, iterative, over file nodes and their `imports` edges.
    std::vector<std::uint32_t> index(g.size(), kNoIndex);
    std::vector<std::uint32_t> low(g.size(), 0);
    std::vector<bool> on_stack(g.size(), false);
    std::vector<std::uint32_t> stack;
    std::uint32_t next = 0;
    std::vector<std::vector<std::string>> cycles;
    const auto imports = [&](std::uint32_t n) {
        std::vector<std::uint32_t> out;
        for (const QueryEdge& e : g.out(n)) {
            if (e.kind == EdgeKind::imports && g.ref(e.node).row == kNoIndex) {
                out.push_back(e.node);
            }
        }
        return out;
    };

    struct Frame {
        std::uint32_t node;
        std::vector<std::uint32_t> succ;
        std::size_t at = 0;
    };

    for (std::uint32_t root = 0; root < g.size(); ++root) {
        if (!g.live(root) || g.ref(root).row != kNoIndex || index[root] != kNoIndex) {
            continue;
        }
        std::vector<Frame> frames;
        const auto enter = [&](std::uint32_t n) {
            index[n] = low[n] = next++;
            stack.push_back(n);
            on_stack[n] = true;
            frames.push_back({n, imports(n), 0});
        };
        enter(root);
        while (!frames.empty()) {
            Frame& f = frames.back();
            if (f.at < f.succ.size()) {
                const std::uint32_t w = f.succ[f.at++];
                if (index[w] == kNoIndex) {
                    enter(w);
                } else if (on_stack[w]) {
                    low[f.node] = std::min(low[f.node], index[w]);
                }
                continue;
            }
            const std::uint32_t n = f.node;
            const bool self_loop = std::find(f.succ.begin(), f.succ.end(), n) != f.succ.end();
            frames.pop_back();
            if (!frames.empty()) {
                low[frames.back().node] = std::min(low[frames.back().node], low[n]);
            }
            if (low[n] != index[n]) {
                continue;
            }
            std::vector<std::string> component;
            std::uint32_t w = 0;
            do {
                w = stack.back();
                stack.pop_back();
                on_stack[w] = false;
                component.push_back(snap.files()[g.ref(w).file]->path);
            } while (w != n);
            if (component.size() > 1 || self_loop) {
                std::sort(component.begin(), component.end());
                cycles.push_back(std::move(component));
            }
        }
    }
    std::sort(cycles.begin(), cycles.end());
    return cycles;
}

} // namespace ulsp::indexer
