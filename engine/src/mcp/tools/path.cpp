// `path`: how `from` reaches `to` — the shortest call/reference/import
// chain, with the source line of every hop so the chain reads without a Read.
// Certain edges only unless `allow_heuristic`; every hop names its edge and
// that edge's provenance. `k` > 1 lists the next-best alternatives too.
#include "engine/core/one_line.hpp"
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::mcp {
namespace {

constexpr std::size_t most_hops = 12;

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
            via = std::string(analysis::graph::to_string(e.kind)) + render::provenance(e);
        }
        out += (i == 0 ? "   " : " → ") + detail::node_line(snap, node) +
               (via.empty() ? "" : "  [" + via + "]") + "\n";
        const auto v = indexer::view(snap, node);
        const auto& src = sources.get(g.ref(node).file);
        if (v.line != 0 && src.state() == render::SourceFile::State::fresh) {
            out += "     " + std::to_string(v.line) + "\t" + core::visible(src.line(v.line)) + "\n";
        }
    }
    return out;
}

/// The question that finds `route`, which is longer than the one asked allows: with more hops, or
/// as far as the most that may be asked for, to a symbol on the way.
render::Call within_reach(const ToolEnv& env, const indexer::DependencyPath& route) {
    auto call = env.call.with("max_hops", std::to_string(std::min(route.edges.size(), most_hops)));
    for (std::size_t at = std::min(most_hops, route.nodes.size() - 1);
         route.edges.size() > most_hops && at != 0; --at) {
        if (const auto row = env.snap->graph().ref(route.nodes[at]).row; row != indexer::kNoIndex) {
            return call.with("to", render::quote(indexer::symbol_handle(*env.snap, row)));
        }
    }
    return call;
}

} // namespace

render::Frame path(const ToolEnv& env, const PathParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    const auto from = detail::rows_of_one(env, p.from, f, "from");
    if (from.empty()) {
        return f;
    }
    const auto to = detail::rows_of_one(env, p.to, f, "to");
    if (to.empty()) {
        return f;
    }
    const auto result = indexer::dependency_paths(
        snap, indexer::RouteEnds(snap, from), indexer::RouteEnds(snap, to), p.allow_heuristic, p.k,
        p.max_hops, [&] { return env.deadline.passed(); });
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
            const std::size_t hops = shortest->edges.size();
            f.summary = "the shortest path is " + std::to_string(hops) + " hops, over max_hops " +
                        std::to_string(p.max_hops);
            f.next.push_back(within_reach(env, *shortest));
            return f; // there is a way: the one back is not what was asked for
        }
        if (result.uncertain_exists) {
            f.summary = "no certain dependency path from " + p.from + " to " + p.to +
                        "; one exists through heuristic or candidate edges";
            f.next.push_back(env.call.with("allow_heuristic", "true"));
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
        f.next.push_back(
            env.call.with("from", render::quote(p.to)).with("to", render::quote(p.from)));
        return f;
    }
    detail::SourceCache sources(snap, env.root);
    if (p.k == 1) {
        f.body += chain(snap, sources, shown[0]);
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

ToolSpec path_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "path",
        .description =
            "How one symbol reaches another: the shortest route over calls, references and "
            "imports, with the source line of every hop. k > 1 adds the next-best routes through "
            "other symbols. Guessed edges are left out unless allow_heuristic.",
        .arguments = {detail::handle_argument("from"), detail::handle_argument("to"),
                      arg::integer("max_hops", 1, most_hops, 6),
                      arg::integer("k", 1, PathParams::max_k, 1, "Routes, best first"),
                      detail::heuristic_argument()},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    PathParams p;
                    p.from = args.text("from");
                    p.to = args.text("to");
                    p.max_hops = static_cast<std::uint32_t>(args.integer("max_hops"));
                    p.k = args.count("k");
                    p.allow_heuristic = args.flag("allow_heuristic");
                    return path(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
