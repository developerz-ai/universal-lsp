// `path`: how `from` reaches `to` — the shortest call/reference/import
// chain, with the source line of every hop so the chain reads without a Read.
// Certain edges only unless `allow_heuristic`; every hop names its edge and
// that edge's provenance.
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"

namespace ulsp::mcp {
namespace {

struct PathParams {
    std::string from;
    std::string to;
    std::uint32_t max_hops = 6;
    bool allow_heuristic = false;
};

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
        indexer::dependency_path(snap, snap.row_node(*a), snap.row_node(*b), p.allow_heuristic);
    const auto& found = result.path;
    if (!found || found->edges.size() > p.max_hops) {
        f.status = "not_found";
        if (found) {
            f.summary = "the shortest path is " + std::to_string(found->edges.size()) +
                        " hops, over max_hops " + std::to_string(p.max_hops);
        } else if (result.uncertain_exists) {
            f.summary = "no certain dependency path from " + p.from + " to " + p.to +
                        "; one exists through heuristic or candidate edges";
            f.next.push_back("path " + detail::json_args({{"from", render::quote(p.from)},
                                                          {"to", render::quote(p.to)},
                                                          {"allow_heuristic", "true"}}));
        } else {
            f.summary = "no dependency path from " + p.from + " to " + p.to;
        }
        f.next.push_back("path " + detail::json_args({{"from", render::quote(p.to)},
                                                      {"to", render::quote(p.from)}}));
        return f;
    }
    detail::SourceCache sources(snap, env.root);
    const auto& g = snap.graph();
    for (std::size_t i = 0; i < found->nodes.size(); ++i) {
        const auto node = found->nodes[i];
        std::string via;
        if (i != 0) {
            const auto& e = found->edges[i - 1];
            via = std::string(analysis::graph::to_string(e.kind)) + detail::provenance(e);
        }
        f.body += (i == 0 ? "   " : " → ") + detail::node_line(snap, node) +
                  (via.empty() ? "" : "  [" + via + "]") + "\n";
        const auto v = indexer::view(snap, node);
        const auto& src = sources.get(g.ref(node).file);
        if (v.line != 0 && src.state() == render::SourceFile::State::fresh) {
            f.body +=
                "     " + std::to_string(v.line) + "\t" + std::string(src.line(v.line)) + "\n";
        }
    }
    f.summary = std::to_string(found->edges.size()) + " hops from " + p.from + " to " + p.to +
                (found->uncertain == 0
                     ? ""
                     : " (" + std::to_string(found->uncertain) + " over uncertain edges)");
    return f;
}

} // namespace

ToolSpec path_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "path",
        .description = "The shortest call/reference/import path from one symbol to another, "
                       "with the source line of every hop and each hop's edge provenance. "
                       "Certain edges only unless allow_heuristic:true (then fewest "
                       "heuristic/candidate hops first).",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("from":{"type":"string","description":"#handle or name"},)j"
            R"j("to":{"type":"string","description":"#handle or name"},)j"
            R"j("max_hops":{"type":"integer","minimum":1,"maximum":12},)j"
            R"j("k":{"type":"integer","minimum":1,"maximum":1,"description":"Paths returned; 1 today"},)j"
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
                    (void)args.integer("k", 1, 1);
                    p.allow_heuristic = args.boolean("allow_heuristic", false);
                    return path(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
