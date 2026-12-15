// `path`: how `from` reaches `to` — the shortest call/reference/import
// chain, with the source line of every hop so the chain reads without a Read.
// Certain edges only unless `allow_heuristic`; every hop names its edge and
// that edge's provenance. `k` > 1 lists the next-best alternatives too.
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"

namespace ulsp::mcp {
namespace {

struct PathParams {
    std::string from;
    std::string to;
    std::uint32_t max_hops = 6;
    std::size_t k = 1;
    bool allow_heuristic = false;
};

/// "" for a path over certain edges only.
std::string uncertain_note(const indexer::DependencyPath& path) {
    return path.uncertain == 0 ? ""
                               : " (" + std::to_string(path.uncertain) + " over uncertain edges)";
}

/// One line per node, each with the edge that led to it and its source line.
std::string chain(const indexer::IndexSnapshot& snap, detail::SourceCache& sources,
                  const indexer::DependencyPath& path) {
    const auto& g = snap.graph();
    std::string out;
    for (std::size_t i = 0; i < path.nodes.size(); ++i) {
        const auto node = path.nodes[i];
        std::string via;
        if (i != 0) {
            const auto& e = path.edges[i - 1];
            via = std::string(analysis::graph::to_string(e.kind)) + detail::provenance(e);
        }
        out += (i == 0 ? "   " : " → ") + detail::node_line(snap, node) +
               (via.empty() ? "" : "  [" + via + "]") + "\n";
        const auto v = indexer::view(snap, node);
        const auto& src = sources.get(g.ref(node).file);
        if (v.line != 0 && src.state() == render::SourceFile::State::fresh) {
            out += "     " + std::to_string(v.line) + "\t" + std::string(src.line(v.line)) + "\n";
        }
    }
    return out;
}

render::Frame path(const ToolEnv& env, const PathParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    const auto a = detail::one_symbol(snap, p.from, "path", f);
    if (!a) {
        return f;
    }
    const auto b = detail::one_symbol(snap, p.to, "path", f);
    if (!b) {
        return f;
    }
    const auto result =
        indexer::dependency_paths(snap, snap.row_node(*a), snap.row_node(*b), p.allow_heuristic,
                                  p.k, p.max_hops, [&] { return env.deadline.passed(); });
    const auto cut_short = [&] {
        f.status = "partial";
        f.retry_after_s = 1;
    };
    const auto& shown = result.paths;
    if (shown.empty()) {
        if (result.truncated) {
            // The search did not finish: nothing found is not "there is none".
            cut_short();
            f.summary = "deadline reached before a path from " + p.from + " to " + p.to +
                        " within " + std::to_string(p.max_hops) + " hops was found or ruled out";
            return f;
        }
        f.status = "not_found";
        if (const auto& shortest = result.shortest_beyond) {
            f.summary = "the shortest path is " + std::to_string(shortest->edges.size()) +
                        " hops, over max_hops " + std::to_string(p.max_hops);
        } else if (result.uncertain_exists) {
            f.summary = "no certain dependency path from " + p.from + " to " + p.to +
                        "; one exists through heuristic or candidate edges";
            f.next.push_back("path " + detail::json_args({{"from", render::quote(p.from)},
                                                          {"to", render::quote(p.to)},
                                                          {"allow_heuristic", "true"}}));
        } else if (result.unexplained && p.k == 1 && !p.allow_heuristic) {
            // One unbounded walk over certain edges finished; only the probe
            // for a guessed route was cut.
            f.summary = "no certain dependency path from " + p.from + " to " + p.to +
                        "; deadline reached before guessed routes were looked for";
        } else if (result.unexplained) {
            f.summary = "no dependency path from " + p.from + " to " + p.to + " within " +
                        std::to_string(p.max_hops) +
                        " hops; deadline reached before a longer one was looked for";
        } else {
            f.summary = "no dependency path from " + p.from + " to " + p.to;
        }
        f.next.push_back("path " + detail::json_args({{"from", render::quote(p.to)},
                                                      {"to", render::quote(p.from)}}));
        return f;
    }
    detail::SourceCache sources(snap, env.root);
    if (p.k == 1) {
        f.body = chain(snap, sources, shown[0]);
        f.summary = std::to_string(shown[0].edges.size()) + " hops from " + p.from + " to " + p.to +
                    uncertain_note(shown[0]);
        return f;
    }
    std::string lengths;
    for (std::size_t i = 0; i < shown.size(); ++i) {
        f.body += (i == 0 ? "" : "\n") + ("path " + std::to_string(i + 1)) + ": " +
                  std::to_string(shown[i].edges.size()) + " hops" + uncertain_note(shown[i]) +
                  "\n" + chain(snap, sources, shown[i]);
        lengths += (i == 0 ? "" : ", ") + std::to_string(shown[i].edges.size());
    }
    f.summary = std::to_string(shown.size()) +
                (shown.size() == 1 ? " path from " : " paths from ") + p.from + " to " + p.to +
                " (" + lengths + " hops)";
    if (const auto& fewer = result.fewer_guesses_beyond) {
        f.summary += "; the route with the fewest uncertain hops is " +
                     std::to_string(fewer->edges.size()) + " hops, over max_hops " +
                     std::to_string(p.max_hops);
    }
    if (result.truncated) {
        cut_short();
        f.summary += "; deadline reached before " + std::to_string(p.k) + " were found";
    } else if (shown.size() < p.k) {
        f.summary += "; no other path within " + std::to_string(p.max_hops) + " hops";
    }
    return f;
}

} // namespace

ToolSpec path_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "path",
        .description = "The shortest call/reference/import path from one symbol to another, "
                       "with the source line of every hop and each hop's edge provenance. "
                       "Certain edges only unless allow_heuristic:true (then fewest "
                       "heuristic/candidate hops first). k > 1 adds the next-best "
                       "alternative routes (loopless, each through different symbols).",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("from":{"type":"string","description":"#handle or name"},)j"
            R"j("to":{"type":"string","description":"#handle or name"},)j"
            R"j("max_hops":{"type":"integer","minimum":1,"maximum":12},)j"
            R"j("k":{"type":"integer","minimum":1,"maximum":5,"description":"Paths returned, best first; default 1"},)j"
            R"j("allow_heuristic":{"type":"boolean","description":"Route through heuristic/candidate edges; default false"},)j"
            R"j("projectPath":{"type":"string"}},)j"
            R"j("required":["from","to"],"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(arguments, "path",
                                        {"from", "to", "max_hops", "k", "allow_heuristic"});
                    PathParams p;
                    p.from = args.require_string("from", 1000);
                    p.to = args.require_string("to", 1000);
                    p.max_hops =
                        static_cast<std::uint32_t>(args.integer("max_hops", 1, 12).value_or(6));
                    p.k = static_cast<std::size_t>(args.integer("k", 1, 5).value_or(1));
                    p.allow_heuristic = args.boolean("allow_heuristic", false);
                    return path(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
