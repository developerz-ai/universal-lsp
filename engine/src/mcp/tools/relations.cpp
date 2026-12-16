// `relations`: one direction of one symbol's neighbourhood, up to 5 hops,
// grouped by file, every uncertain edge tagged with its provenance. Heuristic
// edges (anything not certain) are counted, walked only with allow_heuristic
// (ADR 0010); a node no certain route reaches is uncertain, whatever edge
// reached it.
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <set>

namespace ulsp::mcp {
namespace {

using analysis::graph::EdgeKind;

struct Reached {
    std::uint32_t node = 0;
    std::uint32_t depth = 0;
    indexer::QueryEdge edge;
    /// No route of certain edges reaches it within the depth.
    bool uncertain = false;
};

bool wanted(std::string_view direction, EdgeKind kind) {
    if (direction == "callers" || direction == "callees") {
        return analysis::graph::is_call(kind); // a trait implemented or a type named is no call
    }
    if (direction == "tests") {
        return detail::dependency(kind) && kind != EdgeKind::imports && kind != EdgeKind::exports;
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
    return direction == "callers" || direction == "implementations" || direction == "tests" ||
           direction == "importers";
}

/// Breadth-first over the wanted edges; each node once, at its first depth.
struct Walk {
    std::vector<Reached> reached;
    /// `certain_only`: nodes only an uncertain edge reaches (not walked).
    std::size_t uncertain = 0;
};

Walk walk(const indexer::IndexSnapshot& snap, std::uint32_t start, std::string_view direction,
          std::uint32_t depth, bool certain_only) {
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
    mark(start);
    std::deque<std::pair<std::uint32_t, std::uint32_t>> queue{{start, 0}};
    const bool in = incoming(direction);
    while (!queue.empty()) {
        const auto [n, d] = queue.front();
        queue.pop_front();
        if (d == depth) {
            continue;
        }
        const bool both = direction == "overrides";
        auto edges = in || both ? g.entity_in(n) : g.entity_out(n);
        if (both) {
            const auto outgoing = g.entity_out(n);
            edges.insert(edges.end(), outgoing.begin(), outgoing.end());
        }
        for (const auto& e : edges) {
            if (!wanted(direction, e.kind) || seen[e.node]) {
                continue;
            }
            if (certain_only && !indexer::certain(e)) {
                guessed.insert(e.node);
                continue;
            }
            mark(e.node);
            out.push_back({e.node, d + 1, e, false});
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
    const auto row = detail::one_symbol(snap, p.spec, "relations", f);
    if (!row) {
        return f;
    }
    std::uint32_t start = snap.row_node(*row);
    if (p.direction == "imports" || p.direction == "importers") {
        start = snap.file_node(snap.row_file(*row));
    }
    // Certain first: a node a certain route reaches keeps that route's depth
    // and edge; with allow_heuristic the wider walk adds the rest, uncertain.
    auto [reached, heuristic] = walk(snap, start, p.direction, p.depth, true);
    if (p.allow_heuristic) {
        std::set<std::uint32_t> proven;
        for (const auto& r : reached) {
            proven.insert(r.node);
        }
        for (auto r : walk(snap, start, p.direction, p.depth, false).reached) {
            if (!proven.contains(r.node)) {
                r.uncertain = true;
                reached.push_back(r);
            }
        }
        heuristic = 0;
    }
    if (p.direction == "tests") {
        std::erase_if(reached, [&](const Reached& r) {
            const auto v = indexer::view(snap, r.node);
            return !detail::is_test_path(v.path) && v.kind != "test";
        });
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
    const auto pg = detail::page(reached.size(), p.offset, p.limit);
    f.body = "subject: " + detail::node_line(snap, start) + "\n";
    std::string current;
    std::size_t uncertain = 0;
    for (const auto& r : reached) {
        uncertain += r.uncertain ? 1U : 0U;
    }
    for (std::size_t i = pg.begin; i < pg.end; ++i) {
        const auto& r = reached[i];
        const auto v = indexer::view(snap, r.node);
        if (v.path != current) {
            current = v.path;
            f.body += "\n" + current + "\n";
        }
        f.body += "  " + std::to_string(r.depth) + " " +
                  std::string(analysis::graph::to_string(r.edge.kind)) + "  " +
                  detail::node_line(snap, r.node) + detail::provenance(r.edge) +
                  (r.uncertain && indexer::certain(r.edge) ? " (via an uncertain hop)" : "") + "\n";
    }
    f.summary = std::to_string(reached.size()) + " " + p.direction + " within " +
                std::to_string(p.depth) + (p.depth == 1 ? " hop" : " hops") + " (" +
                std::to_string(reached.size() - uncertain) + " certain, " +
                std::to_string(uncertain) + " uncertain" +
                (heuristic == 0 ? std::string()
                                : "; +" + std::to_string(heuristic) + " uncertain not followed") +
                ")";
    if (heuristic != 0) {
        f.next.push_back("relations " +
                         detail::json_args({{"handle", render::quote(p.spec)},
                                            {"direction", render::quote(p.direction)},
                                            {"depth", std::to_string(p.depth)},
                                            {"allow_heuristic", "true"}}));
    }
    if (const auto& cursor = pg.next_cursor) {
        f.next.push_back(
            "relations " +
            detail::json_args({{"handle", render::quote(p.spec)},
                               {"direction", render::quote(p.direction)},
                               {"depth", std::to_string(p.depth)},
                               {"cursor", render::quote(*cursor)},
                               {"allow_heuristic", p.allow_heuristic ? "true" : "false"}}));
    }
    f.next.push_back(
        "impact " +
        detail::json_args(
            {{"handles", "[" + render::quote(indexer::symbol_handle(snap, *row)) + "]"}}));
    return f;
}

} // namespace

ToolSpec relations_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "relations",
        .description = "One symbol's callers, callees, implementations, overrides, tests, "
                       "imports or importers, up to 5 hops, grouped by file. Certain edges by "
                       "default; heuristic, candidate and synthesized edges are counted and "
                       "walked only with allow_heuristic:true.",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("handle":{"type":"string","description":"#handle or name"},)j"
            R"j("direction":{"type":"string","enum":["callers","callees","implementations","overrides","tests","imports","importers"]},)j"
            R"j("depth":{"type":"integer","minimum":1,"maximum":5},)j"
            R"j("limit":{"type":"integer","minimum":1,"maximum":200},)j"
            R"j("cursor":{"type":"string"},)j"
            R"j("allow_heuristic":{"type":"boolean","description":"Also walk edges that are not certain (heuristic, candidate, synthesized); default false"},)j"
            R"j("projectPath":{"type":"string"}},)j"
            R"j("required":["handle"],"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(
                        arguments, "relations",
                        {"handle", "direction", "depth", "limit", "cursor", "allow_heuristic"});
                    RelationsParams p;
                    p.spec = args.require_string("handle", 1000);
                    p.direction = args.choice("direction",
                                              {"callers", "callees", "implementations", "overrides",
                                               "tests", "imports", "importers"},
                                              "callers");
                    p.depth = static_cast<std::uint32_t>(
                        args.integer("depth", 1, 5).value_or(p.direction == "tests" ? 3 : 1));
                    p.limit = static_cast<std::size_t>(args.integer("limit", 1, 200).value_or(50));
                    p.offset = args.cursor();
                    p.allow_heuristic = args.boolean("allow_heuristic", false);
                    return relations(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
