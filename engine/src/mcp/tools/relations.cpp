// `relations`: one direction of one symbol's neighbourhood, up to 5 hops,
// grouped by file, every uncertain edge tagged with its provenance. Heuristic
// edges (anything not certain) are counted, walked only with allow_heuristic
// (ADR 0010); a node no certain route reaches is uncertain, whatever edge
// reached it. With nothing certain to list, what is one uncertain edge away is the
// answer: a count of it beside a zero reads as a zero.
#include "engine/core/count.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/use_lines.hpp"
#include "engine/index/whole_sets.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/choices.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <deque>
#include <iterator>
#include <map>
#include <ranges>
#include <set>
#include <span>
#include <tuple>
#include <utility>

namespace ulsp::mcp {
namespace {

using analysis::graph::EdgeKind;

/// How many unexplained uses beside a zero are worth finding.
constexpr std::size_t scan_limit = 20;

struct Reached {
    std::uint32_t node = 0;
    std::uint32_t depth = 0;
    indexer::QueryEdge edge;
    /// No route of certain edges reaches it within the depth.
    bool uncertain = false;
    /// `overrides` goes both ways: this one is overridden, by the one it is reached from.
    bool base = false;
    std::uint32_t from = 0; // the node it is reached from
};

bool wanted(std::string_view direction, EdgeKind kind) {
    if (direction == "callers" || direction == "callees") {
        return analysis::graph::is_call(kind); // a trait implemented or a type named is no call
    }
    if (direction == "references" || direction == "tests") {
        return indexer::is_dependency(kind) && kind != EdgeKind::imports &&
               kind != EdgeKind::exports;
    }
    if (direction == "implementations") {
        return kind == EdgeKind::implements || kind == EdgeKind::extends ||
               kind == EdgeKind::extends_candidate;
    }
    if (direction == "overrides") {
        return kind == EdgeKind::overrides;
    }
    return kind == EdgeKind::imports; // imports / importers
}

bool incoming(std::string_view direction) {
    return direction == "callers" || direction == "references" || direction == "implementations" ||
           direction == "tests" || direction == "importers";
}

/// The directions whose empty answer says a symbol is not used.
bool claims_unused(std::string_view direction) {
    return direction == "callers" || direction == "references" || direction == "tests";
}

/// `; 4 other uses (3 reads, 1 references); +1 uncertain other use`: what `callers` leaves out.
std::string other_uses(const indexer::IndexSnapshot& snap, indexer::SymbolNodes symbol) {
    std::map<EdgeKind, std::size_t> kinds;
    std::size_t total = 0;
    std::size_t guessed = 0;
    for (const auto& e : indexer::uses_of(snap, symbol)) {
        if (!indexer::is_dependency(e.kind) || analysis::graph::is_call(e.kind)) {
            continue;
        }
        if (indexer::certain(e)) {
            ++kinds[e.kind];
            ++total;
        } else if (indexer::guesses_other_use(e)) {
            ++guessed;
        }
    }
    std::string out;
    for (const auto& [kind, count] : kinds) {
        out += (out.empty() ? "" : ", ") + std::to_string(count) + " " +
               std::string(analysis::graph::to_string(kind));
    }
    if (total != 0) {
        out = "; " + std::to_string(total) + (total == 1 ? " other use (" : " other uses (") + out +
              ")";
    }
    return out + (guessed == 0 ? "" : "; " + render::uncertain_others(guessed));
}

/// Breadth-first over the wanted edges; each node once, at its first depth.
struct Walk {
    std::vector<Reached> reached;
    /// `certain_only`: nodes only an uncertain edge reaches (not walked).
    std::size_t uncertain = 0;
};

/// `start`: the subject, with every place of a container. `group`: the definitions that the
/// question names together, `start` among them. What can mean each of them and nothing else uses
/// `start` for certain.
Walk walk(const indexer::IndexSnapshot& snap, indexer::SymbolNodes start,
          std::span<const std::uint32_t> group, std::string_view direction, std::uint32_t depth,
          bool certain_only) {
    const auto& g = snap.graph();
    std::vector<Reached> out;
    std::set<std::uint32_t> guessed;
    std::vector<bool> seen(g.size(), false);
    // A C/C++ function's nodes are one: seen together.
    const auto mark = [&](std::uint32_t node) {
        for (const auto twin : g.entity(node)) {
            seen[twin] = true;
        }
    };
    std::deque<std::pair<std::uint32_t, std::uint32_t>> queue;
    for (const auto node : start) {
        mark(node);
        queue.emplace_back(node, 0);
    }
    if (direction == "tests") { // one of what overrides a method is of what that promises
        for (const auto& e : indexer::overriders_of(snap, start.front())) {
            if (certain_only && !indexer::certain(e)) {
                guessed.insert(e.node);
                continue;
            }
            mark(e.node);
            out.push_back({e.node, 1, e, false, false, start.front()});
            queue.emplace_back(e.node, 1);
        }
    }
    const bool in = incoming(direction);
    indexer::UsesWalk uses(snap);
    while (!queue.empty()) {
        const auto [n, d] = queue.front();
        queue.pop_front();
        if (d == depth) {
            continue;
        }
        const bool both = direction == "overrides";
        auto edges = in || both ? uses.uses_of(n) : g.entity_out(n);
        if (in && d == 0) {
            indexer::settle_together(snap, group, edges);
        }
        const std::size_t ins = edges.size();
        if (both) {
            const auto outgoing = g.entity_out(n);
            edges.insert(edges.end(), outgoing.begin(), outgoing.end());
        }
        for (std::size_t i = 0; i < edges.size(); ++i) {
            const auto& e = edges[i];
            if (!wanted(direction, e.kind) || seen[e.node]) {
                continue;
            }
            if (certain_only && !indexer::certain(e)) {
                guessed.insert(e.node);
                continue;
            }
            mark(e.node);
            out.push_back({e.node, d + 1, e, false, both && i >= ins, n});
            queue.emplace_back(e.node, d + 1);
        }
    }
    std::set<std::uint32_t> unseen;
    for (const auto n : guessed) {
        if (!seen[n]) {
            unseen.insert(g.canonical(n));
        }
    }
    return {std::move(out), unseen.size()};
}

/// What the line of `r` says it is to the one it is reached from.
std::string relation(std::string_view direction, const Reached& r) {
    return direction == "overrides" && !r.base
               ? "overridden_by"
               : std::string(analysis::graph::to_string(r.edge.kind));
}

/// The line `unexplained: …` of the symbol `start`, and `summary` with its counts. Where the code
/// has nothing the edges do not say it says that: else a list is read as a part of one. Before it,
/// why the guesses listed under a zero are some.
std::string unexplained_line(const ToolEnv& env, indexer::SymbolNodes start,
                             std::string_view direction, bool zero, std::string& summary) {
    const auto& snap = *env.snap;
    const auto scan = detail::name_scan(env, scan_limit);
    indexer::NameUses uses;
    if (zero) {
        uses = indexer::unexplained_uses(snap, start.front(), scan);
        if (direction != "tests") { // which lists no guess outside them
            indexer::drop_guessed(snap, start, uses);
        }
    } else if (auto open = indexer::open_uses_of_one(snap, start, direction == "callers", scan,
                                                     scan.most_parsed);
               !open.empty()) {
        uses = std::move(open.front().uses);
    }
    if (direction == "tests") {
        const auto elsewhere = [&](const indexer::NameUse& use) {
            return !detail::is_test_path(snap.files()[use.file]->path);
        };
        std::erase_if(uses.unexplained, elsewhere);
        std::erase_if(uses.aliases, elsewhere);
        std::erase_if(uses.elsewhere, elsewhere);
        std::erase_if(uses.quoted, elsewhere);
    }
    const std::size_t n = uses.unexplained.size();
    summary += n == 0 ? ""
                      : "; " + std::to_string(n) + (uses.more ? "+" : "") + " unexplained use" +
                            (n == 1 ? "" : "s") + " of the name";
    const std::size_t renamed = uses.aliases.size();
    summary += renamed == 0 ? ""
                            : "; " + std::to_string(renamed) + " import" +
                                  (renamed == 1 ? "" : "s") + " under another name";
    summary += uses.elsewhere.empty() ? ""
                                      : "; " + core::counted(uses.elsewhere.size(), "use") +
                                            " by its name in another language, unexplained";
    const auto why = zero ? render::guessed_through(snap, uses) : "";
    return why + (why.empty() ? "" : "\n") + "unexplained: " + render::unexplained(snap, uses) +
           "\n";
}

/// The lines of the list, each the places in `reached` it tells of. Outward, the definitions
/// one guess of a hop may mean are one line, after those of the edges that lead somewhere;
/// inward, each is a user of its own.
std::vector<std::vector<std::size_t>> lines_of(const indexer::IndexSnapshot& snap,
                                               const std::vector<Reached>& reached,
                                               std::string_view direction) {
    std::vector<std::vector<std::size_t>> lines;
    for (std::size_t begin = 0; begin < reached.size();) {
        std::vector<indexer::Related> hop;
        for (std::size_t i = begin; i < reached.size() && reached[i].depth == reached[begin].depth;
             ++i) {
            hop.push_back({reached[i].node, reached[i].edge});
            if (incoming(direction)) {
                hop.back().edge.candidates = 0; // no guess to share
            }
        }
        for (auto& line : render::by_guess(snap, hop)) {
            for (auto& at : line) {
                at += begin;
            }
            lines.push_back(std::move(line));
        }
        begin += hop.size();
    }
    std::ranges::stable_partition(lines, [](const auto& line) { return line.size() == 1; });
    return lines;
}

/// `  at lines 9, 14` for each of `lines`: where the listed symbol uses the one it is reached
/// from, or the subject uses it. An agent opens that next. "" where the use is of a hop between
/// two others, a line tells of several, or the subject has several places to use it at.
std::vector<std::string> where_used(const ToolEnv& env, indexer::SymbolNodes start,
                                    std::string_view direction, const std::vector<Reached>& reached,
                                    std::span<const std::vector<std::size_t>> lines) {
    const bool in = incoming(direction);
    std::vector<std::string> out(lines.size());
    std::vector<indexer::UseEdge> edges;
    std::vector<std::size_t> at;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const Reached& r = reached[lines[i].front()];
        if (lines[i].size() == 1 && indexer::is_dependency(r.edge.kind) &&
            (in || (start.size() == 1 && r.from == start.front()))) {
            edges.push_back(in ? indexer::UseEdge{r.node, r.from}
                               : indexer::UseEdge{r.from, r.node});
            at.push_back(i);
        }
    }
    const auto used = indexer::use_lines(*env.snap, edges, detail::name_scan(env, 1));
    for (std::size_t k = 0; k < at.size(); ++k) {
        out[at[k]] = render::use_lines(used[k], !in);
    }
    return out;
}

struct RelationsParams {
    std::string spec;
    std::string direction = "callers";
    std::uint32_t depth = 1;
    std::size_t limit = 50;
    std::size_t offset = 0;
    bool allow_heuristic = false;
};

render::Frame relations(const ToolEnv& env, const RelationsParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    const auto one = detail::one_symbol(env, p.spec, f, "handle");
    const auto& rows = one.rows;
    if (rows.empty()) {
        return f;
    }
    const std::string not_meant = render::passed_over(snap, p.spec, one.others);
    if (!not_meant.empty()) { // after what was asked about
        f.body.erase(f.body.find(not_meant), not_meant.size());
    }
    // Every place of a container; of overloads the first, and the others are named below.
    const auto places = indexer::places_of(snap, rows);
    auto start = indexer::nodes_of(snap, places.empty() ? std::span(rows).first(1) : places);
    if (p.direction == "imports" || p.direction == "importers") {
        for (auto& node : start) {
            node = snap.file_node(snap.graph().ref(node).file);
        }
        std::ranges::sort(start);
        start.erase(std::unique(start.begin(), start.end()), start.end());
    }
    // Certain first: a node a certain route reaches keeps that route's depth
    // and edge; with allow_heuristic the wider walk adds the rest, uncertain.
    const bool of_files = snap.graph().ref(start.front()).row == indexer::kNoIndex;
    const auto group = of_files ? start : indexer::nodes_of(snap, rows);
    auto [reached, heuristic] = walk(snap, start, group, p.direction, p.depth, true);
    const auto keep_tests = [&] {
        if (p.direction == "tests") {
            std::erase_if(reached, [&](const Reached& r) {
                return !detail::is_test_path(indexer::view(snap, r.node).path);
            });
        }
    };
    std::set<std::uint32_t> proven;
    for (const auto& r : reached) {
        proven.insert(r.node);
    }
    keep_tests();
    const bool guessing = !p.allow_heuristic && reached.empty() && heuristic != 0;
    // One hop is what the zero is about; a test is at the end of several.
    const bool far = p.depth == 1 || p.direction == "tests";
    if (p.allow_heuristic || guessing) {
        const auto depth = p.allow_heuristic || far ? p.depth : 1;
        for (auto r : walk(snap, start, group, p.direction, depth, false).reached) {
            if (!proven.contains(r.node)) {
                r.uncertain = true;
                reached.push_back(r);
            }
        }
        heuristic = 0;
        keep_tests();
    }

    // Certain edges first, then by file and line: what to trust leads. Keys
    // are built once per node, not per comparison: a depth-5 caller set on a
    // hub is thousands of nodes (440 ms on django when built per comparison).
    struct Key {
        bool uncertain;
        std::uint32_t depth;
        std::string_view path;
        std::uint32_t line;
        std::size_t at;
    };

    std::vector<Key> keys;
    keys.reserve(reached.size());
    const auto& t = snap.symbols();
    for (std::size_t i = 0; i < reached.size(); ++i) {
        const auto& ref = snap.graph().ref(reached[i].node);
        keys.push_back({reached[i].uncertain, reached[i].depth, snap.files()[ref.file]->path,
                        ref.row == indexer::kNoIndex ? 0U : t.start_line[ref.row] + 1, i});
    }
    std::ranges::sort(keys, [](const Key& a, const Key& b) {
        return std::tie(a.uncertain, a.depth, a.path, a.line, a.at) <
               std::tie(b.uncertain, b.depth, b.path, b.line, b.at);
    });
    std::vector<Reached> ordered;
    ordered.reserve(reached.size());
    for (const Key& k : keys) {
        ordered.push_back(reached[k.at]);
    }
    reached = std::move(ordered);
    const auto lines = lines_of(snap, reached, p.direction);
    auto pg = detail::page(lines.size(), p.offset, p.limit);
    f.body += "subject: " +
              (places.empty() ? detail::node_line(snap, start.front())
                              : render::opened_in(snap, places)) +
              "\n";
    // A zero is what the index proved, never that nothing uses the symbol, and one proven user
    // says nothing of the others. After the list, on its first page, which leaves room for it.
    const bool zero = reached.empty() || guessing;
    std::string also;
    std::string unexplained;
    if (claims_unused(p.direction) && (p.offset == 0 || reached.empty())) {
        unexplained = zero || p.depth == 1
                          ? unexplained_line(env, start, p.direction, zero, also)
                          : "unexplained: not looked for past one hop: depth 1 lists the uses of "
                            "the name no edge explains\n";
    }
    pg.after = unexplained.size() + not_meant.size();
    std::string current;
    std::size_t uncertain = 0;
    for (const auto& r : reached) {
        uncertain += r.uncertain ? 1U : 0U;
    }
    const auto used_at = where_used(env, start, p.direction, reached,
                                    std::span(lines).subspan(pg.begin, pg.end - pg.begin));
    for (std::size_t i = pg.begin; i < pg.end; ++i) {
        const auto& r = reached[lines[i].front()];
        const bool alone = lines[i].size() == 1;
        const std::string path =
            alone ? indexer::view(snap, r.node).path : "guesses, a line for each name";
        std::vector<std::uint32_t> nodes;
        for (const auto at : lines[i]) {
            nodes.push_back(reached[at].node);
        }
        const std::string line =
            (path == current ? "" : "\n" + path + "\n") + "  " + std::to_string(r.depth) + " " +
            relation(p.direction, r) + "  " +
            (alone ? detail::node_line(snap, r.node) : render::guess_line(snap, nodes)) +
            render::provenance(r.edge) +
            (r.uncertain && indexer::certain(r.edge) ? " (via an uncertain hop)" : "") +
            used_at[i - pg.begin] + "\n";
        if (!pg.takes(i, f, line)) {
            break;
        }
        current = path;
        f.body += line;
    }
    if (std::ranges::any_of(reached,
                            [](const Reached& r) { return render::by_whole_set(r.edge); })) {
        f.body += render::whole_group_note;
    }
    f.body += (unexplained.empty() || reached.empty() ? "" : "\n") + unexplained;
    const std::string hops =
        " within " + std::to_string(p.depth) + (p.depth == 1 ? " hop" : " hops");
    const std::string not_followed =
        heuristic == 0 ? "" : "+" + std::to_string(heuristic) + " uncertain not followed";
    const std::string others =
        zero && p.direction == "callers" ? other_uses(snap, start) : std::string();
    if (zero && claims_unused(p.direction)) {
        const std::string listed =
            reached.empty() ? "" : "+" + std::to_string(reached.size()) + " uncertain";
        f.summary = "0 " + p.direction + " proven" + hops +
                    (heuristic == 0 && listed.empty() ? "" : " (" + listed + not_followed + ")") +
                    others + also;
    } else {
        f.summary = std::to_string(reached.size()) + " " + p.direction + hops + " (" +
                    std::to_string(reached.size() - uncertain) + " certain, " +
                    std::to_string(uncertain) + " uncertain" +
                    (heuristic == 0 ? "" : "; " + not_followed) + ")";
        f.summary += also;
    }
    f.body += (not_meant.empty() ? "" : "\n" + not_meant) +
              render::other_matches(snap, p.spec, rows, places);
    if (!others.empty()) { // a class has no callers: what does use it is one step away
        f.next.push_back(env.call.without("cursor").with("direction", render::quote("references")));
    }
    if (heuristic != 0 || (guessing && !far)) {
        f.next.push_back(env.call.without("cursor").with("allow_heuristic", "true"));
    }
    if (const auto& cursor = pg.next_cursor) {
        f.next.push_back(env.call.with("cursor", render::quote(*cursor)));
    }
    f.next.push_back(detail::impact_of({indexer::symbol_handle(snap, rows.front())}));
    return f;
}

} // namespace

ToolSpec relations_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "relations",
        .description = "Who uses one symbol and what it uses: callers, references (every use: "
                       "calls, reads, writes, types), callees, implementations, overrides, tests, "
                       "imports or importers, up to 5 hops away. Guessed edges are counted; "
                       "allow_heuristic follows them. Ends with the uses no edge explains.",
        .arguments = {detail::handle_argument(),
                      arg::choice("direction",
                                  {"callers", "references", "callees", "implementations",
                                   "overrides", "tests", "imports", "importers"},
                                  "callers"),
                      arg::integer("depth", 1, 5, std::nullopt, "Hops; default 1, for tests 3"),
                      detail::limit_argument(200, 50), detail::cursor_argument(),
                      detail::heuristic_argument()},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    RelationsParams p;
                    p.spec = args.text("handle");
                    p.direction = args.text("direction");
                    p.depth = static_cast<std::uint32_t>(
                        args.optional_integer("depth").value_or(p.direction == "tests" ? 3 : 1));
                    p.limit = args.count("limit");
                    p.offset = args.cursor();
                    p.allow_heuristic = args.flag("allow_heuristic");
                    return relations(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
