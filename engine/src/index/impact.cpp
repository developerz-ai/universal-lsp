// Walk-shaped queries over the snapshot's CSR: impact (reverse dependency
// BFS) and import cycles (Tarjan). Where a walk starts, from a diff or files:
// changed_seeds.cpp. Paths: paths.cpp.
#include "analysis/index/symbol_table.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/index/test_evidence.hpp"
#include "engine/index/whole_sets.hpp"
#include "index/association_users.hpp"
#include "index/test_files.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::Provenance;

/// Breadth-first over the uses of `seeds` (callers.hpp). `certain_only`: an edge that
/// is not certain is not followed, unless what it can mean was all reached (whole_sets.hpp);
/// the nodes only such edges reach are `guesses`, counted in `uncertain`; `out.written` are among
/// them. Ends early, `cut`, once `stop` says so.
void reverse_walk(const IndexSnapshot& snap, const std::vector<std::uint32_t>& seeds,
                  std::uint32_t depth, bool certain_only, const std::function<bool()>& stop,
                  Impact& out) {
    const QueryGraph& g = snap.graph();
    std::vector<std::uint32_t> seen(g.size(), kNoIndex);
    std::deque<std::uint32_t> queue;
    std::set<std::uint32_t> guessed;
    std::map<std::uint32_t, std::uint32_t> holders; // by an association, and how far away
    UsesWalk uses(snap);
    AssociationUsers associations(snap);
    std::uint32_t at_depth = 0; // of the node the walk is at: what is further is not reached yet
    WholeSets sets(
        snap, [&](std::uint32_t node) { return seen[node] != kNoIndex && seen[node] <= at_depth; });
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
    for (const auto s : seeds) { // what overrides a changed method, one hop away each
        for (const QueryEdge& e : overriders_of(snap, s)) {
            if (seen[e.node] != kNoIndex) {
                continue;
            }
            if (depth == 0) {
                out.deeper = true;
            } else if (certain_only && !certain(e)) {
                guessed.insert(e.node);
            } else {
                mark(e.node, 1);
                out.items.push_back({.node = e.node, .depth = 1, .via = e.kind});
                queue.push_back(e.node);
            }
        }
    }
    for (const GoneUse& use : out.written) {
        if (seen[use.user] != kNoIndex) {
            continue;
        }
        if (depth == 0) {
            out.deeper = true;
        } else if (certain_only) {
            guessed.insert(use.user);
        } else {
            mark(use.user, 1);
            out.items.push_back(
                {.node = use.user, .depth = 1, .via = EdgeKind::references_candidate});
            queue.push_back(use.user);
        }
    }
    while (!queue.empty()) {
        if (stop && stop()) {
            out.cut = true;
            break;
        }
        const std::uint32_t n = queue.front();
        queue.pop_front();
        auto edges = uses.users_of(n);
        if (certain_only) {
            at_depth = seen[n];
            sets.settle(n, edges);
            for (const QueryEdge& e : associations.follow(n, edges)) {
                if (seen[e.node] != kNoIndex || holders.contains(e.node)) {
                    continue;
                }
                if (seen[n] == depth) {
                    out.deeper = true;
                    break;
                }
                holders.emplace(e.node, seen[n] + 1);
                out.items.push_back({.node = e.node, .depth = seen[n] + 1, .via = e.kind});
            }
        }
        for (const QueryEdge& e : edges) {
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
            if (!holders.contains(e.node)) { // it is told already, and no further away
                out.items.push_back({.node = e.node,
                                     .depth = seen[e.node],
                                     .via = e.kind,
                                     .whole_set = certain(e) ? e.candidates : std::uint16_t{0}});
            }
            queue.push_back(e.node);
        }
    }
    // Who names a class that only has an association may use it through that, or nothing of it.
    for (const auto& [holder, at] : holders) {
        if (seen[holder] != kNoIndex) {
            continue;
        }
        for (const QueryEdge& e : uses_of(snap, holder)) {
            if (is_dependency(e.kind) && !holders.contains(e.node)) {
                if (at == depth) {
                    out.deeper = true;
                    break;
                }
                guessed.insert(e.node);
            }
        }
    }
    std::set<std::uint32_t> unseen;
    for (const auto n : guessed) {
        if (seen[n] == kNoIndex) {
            unseen.insert(g.canonical(n));
        }
    }
    out.uncertain = unseen.size();
    out.guesses.assign(unseen.begin(), unseen.end());
}

/// tests_reaching() for a few symbols: breadth first, with every node knowing which of them it
/// was reached from. It is gone through again when a longer way brings another of them.
class TestWalk {
public:
    /// How many symbols there are bits for.
    static constexpr std::size_t most = 64;

    /// `proven`: over certain edges alone, and what is found is TestsReached::proven.
    TestWalk(const IndexSnapshot& snap, const TestFiles& tests, bool proven)
        : snap_(snap), tests_(tests), proven_(proven), uses_(snap), associations_(snap),
          seen_(snap.graph().size(), 0), fresh_(snap.graph().size(), 0),
          files_(snap.files().size(), 0) {}

    void run(std::span<const std::uint32_t> nodes, std::uint32_t depth,
             const std::function<bool()>& stop, std::span<TestsReached> out) {
        const QueryGraph& g = snap_.graph();
        std::vector<std::uint32_t> level;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto by = Origins{1} << i;
            reach(nodes[i], by, level);
            for (const QueryEdge& e : overriders_of(snap_, nodes[i])) {
                if (follows(e)) {
                    reach(e.node, by, level); // their tests are of what it promises
                }
            }
            for (const auto twin : g.entity(nodes[i])) {
                files_[g.ref(twin).file] |= by;
            }
        }
        bool cut = false;
        for (std::uint32_t hop = 0; hop < depth && !level.empty() && !cut; ++hop) {
            std::vector<std::uint32_t> next;
            std::vector<Origins> from; // of `level`: the next one has the same nodes in it
            from.reserve(level.size());
            for (const auto node : level) {
                from.push_back(std::exchange(fresh_[node], 0));
            }
            for (std::size_t i = 0; i < level.size() && !cut; ++i) {
                cut = stop && stop();
                if (cut) {
                    break;
                }
                auto edges = uses_.users_of(level[i], from[i]);
                if (proven_) {
                    associations_.follow(level[i], edges);
                }
                for (const QueryEdge& e : edges) {
                    if (is_dependency(e.kind) && follows(e)) {
                        reach(e.node, from[i], next);
                    }
                }
            }
            level = std::move(next);
        }
        for (std::uint32_t file = 0; file < files_.size(); ++file) { // in the order of paths
            if (files_[file] == 0) {
                continue;
            }
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                const auto by = Origins{1} << i;
                if ((files_[file] & by) != 0 && test_reached(file, by)) {
                    (proven_ ? out[i].proven : out[i].files).push_back(snap_.files()[file]->path);
                }
            }
        }
        for (auto& each : out) {
            each.cut = each.cut || cut;
        }
    }

private:
    using Origins = std::uint64_t; // a bit for each symbol asked about

    bool follows(const QueryEdge& e) const { return !proven_ || certain(e); }

    /// Three guesses away is most of a program, and to tell whether a test stands in a file of it
    /// what is indexed of each has to be read: over guesses the path alone says.
    bool test_reached(std::uint32_t file, Origins by) const {
        return proven_ ? tests_.reached(file,
                                        [&](std::uint32_t test) { return (seen_[test] & by) != 0; })
                       : tests_.runs_by_path(file);
    }

    void reach(std::uint32_t node, Origins by, std::vector<std::uint32_t>& level) {
        const Origins added = by & ~seen_[node];
        if (added == 0) {
            return;
        }
        for (const auto twin : snap_.graph().entity(node)) { // a C/C++ function's are one
            seen_[twin] |= added;
        }
        files_[snap_.graph().ref(node).file] |= added;
        if (fresh_[node] == 0) {
            level.push_back(node);
        }
        fresh_[node] |= added;
    }

    const IndexSnapshot& snap_;
    const TestFiles& tests_;
    bool proven_;
    UsesWalk uses_;
    AssociationUsers associations_;
    std::vector<Origins> seen_;  // by node
    std::vector<Origins> fresh_; // of those, what the next hop goes on from
    std::vector<Origins> files_; // by file
};

/// The files of the seeds and the items, once each, in the snapshot's order: by path. And which
/// of them are tests.
struct FilesOf {
    std::vector<std::uint32_t> files;
    std::vector<std::string> tests;
};

/// `proven`: of the items that are no guess alone.
FilesOf files_of(const IndexSnapshot& snap, const Impact& reached, bool proven) {
    const QueryGraph& g = snap.graph();
    FilesOf out;
    std::vector<bool> nodes(g.size(), false);
    for (const auto s : reached.seeds) {
        for (const auto twin : g.entity(s)) {
            nodes[twin] = true;
            out.files.push_back(g.ref(twin).file);
        }
    }
    for (const auto& item : reached.items) {
        if (!proven || !item.heuristic) {
            nodes[item.node] = true;
            out.files.push_back(g.ref(item.node).file);
        }
    }
    std::ranges::sort(out.files);
    out.files.erase(std::unique(out.files.begin(), out.files.end()), out.files.end());
    const TestFiles tests(snap);
    for (const auto file : out.files) {
        if (tests.reached(file, [&](std::uint32_t test) { return nodes[test]; })) {
            out.tests.push_back(snap.files()[file]->path);
        }
    }
    return out;
}

/// `tests`, paths of files with an item or a seed in them: the nearest to the change first.
std::vector<std::string> nearest_first(const IndexSnapshot& snap, const Impact& reached,
                                       std::vector<std::string> tests) {
    std::map<std::string_view, std::uint32_t> near;
    for (const auto seed : reached.seeds) {
        for (const auto twin : snap.graph().entity(seed)) {
            near.insert_or_assign(snap.files()[snap.graph().ref(twin).file]->path, 0);
        }
    }
    for (const auto& item : reached.items) { // by depth
        if (!item.heuristic) {
            near.try_emplace(snap.files()[snap.graph().ref(item.node).file]->path, item.depth);
        }
    }
    std::ranges::stable_sort(tests, {}, [&](const std::string& path) { return near.at(path); });
    return tests;
}

} // namespace

std::vector<TestsReached> tests_reaching(const IndexSnapshot& snap,
                                         std::span<const std::uint32_t> nodes, std::uint32_t depth,
                                         const std::function<bool()>& stop) {
    const TestFiles tests(snap);
    std::vector<TestsReached> out(nodes.size());
    for (std::size_t first = 0; first < nodes.size(); first += TestWalk::most) {
        const auto count = std::min(TestWalk::most, nodes.size() - first);
        for (const bool proven : {false, true}) {
            TestWalk(snap, tests, proven)
                .run(nodes.subspan(first, count), depth, stop,
                     std::span(out).subspan(first, count));
        }
    }
    return out;
}

Impact impact(const IndexSnapshot& snap, std::vector<std::uint32_t> seeds, std::uint32_t depth,
              bool allow_heuristic, const std::function<bool()>& stop,
              std::span<const GoneDefinition> gone) {
    const QueryGraph& g = snap.graph();
    Impact out;
    for (const GoneDefinition& each : gone) {
        out.written.insert(out.written.end(), each.uses.begin(), each.uses.end());
        out.gone.push_back(each.name);
    }
    std::sort(seeds.begin(), seeds.end());
    seeds.erase(std::unique(seeds.begin(), seeds.end()), seeds.end());
    out.seeds = std::move(seeds);
    reverse_walk(snap, out.seeds, depth, true, stop, out);
    if (allow_heuristic) {
        // A dependent a certain route reaches keeps that route's depth and edge; the wider
        // walk adds only the ones no certain route reaches.
        Impact wide;
        wide.written = out.written;
        reverse_walk(snap, out.seeds, depth, false, stop, wide);
        out.deeper = wide.deeper;
        out.cut = out.cut || wide.cut;
        out.uncertain = 0;
        out.guesses.clear();
        std::vector<bool> proven(g.size(), false);
        for (const auto& item : out.items) {
            for (const auto twin : g.entity(item.node)) { // the other walk may come to that one
                proven[twin] = true;
            }
        }
        for (auto item : wide.items) {
            if (!proven[item.node]) {
                item.heuristic = true;
                out.items.push_back(item);
                out.guesses.push_back(item.node);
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

    auto [files, tests] = files_of(snap, out, false);
    for (const auto file : files) {
        out.files.push_back(snap.files()[file]->path);
    }
    out.proven_tests =
        nearest_first(snap, out, allow_heuristic ? files_of(snap, out, true).tests : tests);
    out.tests = std::move(tests);
    return out;
}

Risk risk(const IndexSnapshot& snap, const Impact& impact, const TestEvidence& tests) {
    Risk out;
    out.tests = tests_told(impact, tests).size();
    out.known = tests.describe();
    out.fan_in = static_cast<std::size_t>(std::ranges::count(impact.items, 1U, &ImpactItem::depth));
    out.exported = std::ranges::any_of(impact.seeds, [&](std::uint32_t seed) {
        const auto row = snap.graph().ref(seed).row;
        return row != kNoIndex &&
               (snap.symbols().flags[row] & analysis::index::symbol_flags::exported) != 0;
    });
    constexpr std::size_t wide = 10;
    constexpr std::size_t some = 3;
    const bool untested = tests.proven.empty();
    out.level = (out.fan_in >= wide || out.exported) && untested ? "high"
                : out.fan_in >= some || out.exported || untested ? "medium"
                                                                 : "low";
    return out;
}

std::string Risk::describe() const {
    return std::string(level) + " (fan-in " + std::to_string(fan_in) + ", public API " +
           (exported ? "yes" : "no") + ", tests " + known + ")";
}

bool certain(const QueryEdge& edge) noexcept {
    return !analysis::graph::is_candidate(edge.kind) &&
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
