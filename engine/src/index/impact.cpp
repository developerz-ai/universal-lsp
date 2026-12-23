// Walk-shaped queries over the snapshot's CSR: impact (reverse dependency
// BFS) and import cycles (Tarjan). Where a walk starts, from a diff or files:
// changed_seeds.cpp. Paths: paths.cpp.
#include "analysis/index/symbol_table.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"

#include <algorithm>
#include <deque>
#include <set>
#include <tuple>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::Provenance;

bool is_test_path(std::string_view path) {
    return (analysis::index::path_flags(path) & analysis::index::symbol_flags::test) != 0;
}

/// Breadth-first over the uses of `seeds` (callers.hpp). `certain_only`: an edge that
/// is not certain is not followed; the nodes only such edges reach are
/// counted in `uncertain`. Ends early, `cut`, once `stop` says so.
void reverse_walk(const IndexSnapshot& snap, const std::vector<std::uint32_t>& seeds,
                  std::uint32_t depth, bool certain_only, const std::function<bool()>& stop,
                  Impact& out) {
    const QueryGraph& g = snap.graph();
    std::vector<std::uint32_t> seen(g.size(), kNoIndex);
    std::deque<std::uint32_t> queue;
    std::set<std::uint32_t> guessed;
    // A C/C++ function's nodes are one: reached together.
    const auto mark = [&](std::uint32_t node, std::uint32_t at) {
        for (const auto twin : g.entity(node)) {
            seen[twin] = at;
        }
    };
    for (const auto s : seeds) {
        mark(s, 0);
        queue.push_back(s);
    }
    while (!queue.empty()) {
        if (stop && stop()) {
            out.cut = true;
            break;
        }
        const std::uint32_t n = queue.front();
        queue.pop_front();
        for (const QueryEdge& e : uses_of(snap, n)) {
            if (!is_dependency(e.kind) || seen[e.node] != kNoIndex) {
                continue;
            }
            if (certain_only && !certain(e)) {
                if (seen[n] < depth) {
                    guessed.insert(e.node);
                }
                continue;
            }
            if (seen[n] == depth) {
                out.deeper = true; // this node's walk ends
                break;
            }
            mark(e.node, seen[n] + 1);
            out.items.push_back({e.node, seen[e.node], e.kind, false});
            queue.push_back(e.node);
        }
    }
    std::set<std::uint32_t> unseen;
    for (const auto n : guessed) {
        if (seen[n] == kNoIndex) {
            unseen.insert(g.canonical(n));
        }
    }
    out.uncertain = unseen.size();
}

/// The files of the seeds and the items, once each, in the snapshot's order: by path.
std::vector<std::uint32_t> files_of(const QueryGraph& g, const Impact& reached) {
    std::vector<std::uint32_t> files;
    for (const auto s : reached.seeds) {
        for (const auto twin : g.entity(s)) {
            files.push_back(g.ref(twin).file);
        }
    }
    for (const auto& item : reached.items) {
        files.push_back(g.ref(item.node).file);
    }
    std::ranges::sort(files);
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return files;
}

} // namespace

TestsReached tests_reaching(const IndexSnapshot& snap, std::uint32_t node, std::uint32_t depth,
                            const std::function<bool()>& stop) {
    Impact reached;
    reached.seeds = {node};
    reverse_walk(snap, reached.seeds, depth, false, stop, reached);
    TestsReached out{{}, reached.cut};
    for (const auto file : files_of(snap.graph(), reached)) {
        if (const std::string& path = snap.files()[file]->path; is_test_path(path)) {
            out.files.push_back(path);
        }
    }
    return out;
}

Impact impact(const IndexSnapshot& snap, std::vector<std::uint32_t> seeds, std::uint32_t depth,
              bool allow_heuristic, const std::function<bool()>& stop) {
    const QueryGraph& g = snap.graph();
    Impact out;
    std::sort(seeds.begin(), seeds.end());
    seeds.erase(std::unique(seeds.begin(), seeds.end()), seeds.end());
    out.seeds = std::move(seeds);
    reverse_walk(snap, out.seeds, depth, true, stop, out);
    if (allow_heuristic) {
        // A dependent a certain route reaches keeps that route's depth and edge; the wider
        // walk adds only the ones no certain route reaches.
        Impact wide;
        reverse_walk(snap, out.seeds, depth, false, stop, wide);
        out.deeper = wide.deeper;
        out.cut = out.cut || wide.cut;
        out.uncertain = 0;
        std::vector<bool> proven(g.size(), false);
        for (const auto& item : out.items) {
            proven[item.node] = true;
        }
        for (auto item : wide.items) {
            if (!proven[item.node]) {
                item.heuristic = true;
                out.items.push_back(item);
            }
        }
    }
    // By depth, then path (a snapshot's files are sorted by it), then line. A hub has tens
    // of thousands of dependents: compared as numbers, no string made for any of them.
    const auto& t = snap.symbols();
    const auto place = [&](const ImpactItem& item) {
        const auto& ref = g.ref(item.node);
        return std::tuple(item.depth, ref.file,
                          ref.row == kNoIndex ? 0U : t.start_line[ref.row] + 1);
    };
    std::ranges::stable_sort(out.items, {}, place);

    for (const auto file : files_of(g, out)) {
        const std::string& path = snap.files()[file]->path;
        out.files.push_back(path);
        if (is_test_path(path)) {
            out.tests.push_back(path);
        }
    }
    return out;
}

Risk risk(const IndexSnapshot& snap, const Impact& impact) {
    Risk out;
    out.tests = impact.tests.size();
    out.fan_in = static_cast<std::size_t>(std::ranges::count(impact.items, 1U, &ImpactItem::depth));
    out.exported = std::ranges::any_of(impact.seeds, [&](std::uint32_t seed) {
        const auto row = snap.graph().ref(seed).row;
        return row != kNoIndex &&
               (snap.symbols().flags[row] & analysis::index::symbol_flags::exported) != 0;
    });
    constexpr std::size_t wide = 10;
    constexpr std::size_t some = 3;
    const bool untested = out.tests == 0;
    out.level = (out.fan_in >= wide || out.exported) && untested ? "high"
                : out.fan_in >= some || out.exported || untested ? "medium"
                                                                 : "low";
    return out;
}

std::string Risk::describe() const {
    return std::string(level) + " (fan-in " + std::to_string(fan_in) + ", public API " +
           (exported ? "yes" : "no") + ", tests " + std::to_string(tests) + ")";
}

bool certain(const QueryEdge& edge) noexcept {
    return edge.candidates == 0 && !analysis::graph::is_candidate(edge.kind) &&
           (edge.provenance == Provenance::resolved || edge.provenance == Provenance::name_unique);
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
