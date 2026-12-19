// `search`: ranked symbol search, one line per hit: handle, kind, name,
// path:line, signature. Filters narrow a wider candidate list; pages via cursor.
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"

namespace ulsp::mcp {
namespace {

constexpr std::size_t candidate_pool = 500;

struct SearchParams {
    std::string query;
    std::string kind;
    std::string lang;
    std::string path;
    std::size_t limit = 20;
    std::size_t offset = 0;
};

render::Frame search(const ToolEnv& env, const SearchParams& p) {
    const auto& snap = *env.snap;
    const auto& t = snap.symbols();
    std::vector<indexer::SearchHit> hits;
    for (const auto& hit : indexer::search(snap, p.query, candidate_pool)) {
        const auto v = indexer::view(snap, snap.row_node(hit.row));
        if ((!p.kind.empty() && v.kind != p.kind) ||
            (!p.lang.empty() && t.language(hit.row) != p.lang) ||
            (!p.path.empty() && !v.path.starts_with(p.path))) {
            continue;
        }
        hits.push_back(hit);
    }
    render::Frame f;
    if (hits.empty()) {
        f = detail::not_found(snap, p.query, "symbol");
        f.summary = "no symbols match \"" + p.query + "\" with these filters";
        return f;
    }
    const auto pg = detail::page(hits.size(), p.offset, p.limit);
    detail::SourceCache sources(snap, env.root);
    for (std::size_t i = pg.begin; i < pg.end; ++i) {
        const auto row = hits[i].row;
        const auto v = indexer::view(snap, snap.row_node(row));
        f.body += indexer::symbol_handle(snap, row) + " " + v.kind + " " + v.name + " " + v.path +
                  ":" + std::to_string(v.line);
        if (const auto sig = sources.signature(row)) {
            f.body += "  " + *sig;
        }
        f.body += "\n";
    }
    f.summary = std::to_string(hits.size()) + " matches for \"" + p.query + "\"; " +
                (pg.begin < pg.end
                     ? "showing " + std::to_string(pg.begin + 1) + "-" + std::to_string(pg.end)
                     : std::string("the cursor is past the last one"));
    if (const auto& cursor = pg.next_cursor) {
        f.next.push_back("search " + detail::json_args({{"query", render::quote(p.query)},
                                                        {"cursor", render::quote(*cursor)}}));
    }
    if (pg.begin < pg.end) {
        f.next.push_back(
            "symbol " +
            detail::json_args(
                {{"handle", render::quote(indexer::symbol_handle(snap, hits[pg.begin].row))}}));
    }
    return f;
}

} // namespace

ToolSpec search_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "search",
        .description = "Ranked symbol search by name, qualified name or words. One line per "
                       "hit: #handle kind name path:line signature. Handles are accepted by "
                       "every other tool in place of a name.",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("query":{"type":"string","maxLength":2000},)j"
            R"j("kind":{"type":"string","description":"function, method, class, route, ..."},)j"
            R"j("lang":{"type":"string","description":"Language id: typescript, python, ..."},)j"
            R"j("path":{"type":"string","description":"Only paths starting with this prefix"},)j"
            R"j("limit":{"type":"integer","minimum":1,"maximum":100},)j"
            R"j("cursor":{"type":"string","description":"From a previous answer's next: line"},)j"
            R"j("federated":{"type":"boolean","description":"Also search every other workspace this server has loaded (default false)"},)j"
            R"j("projectPath":{"type":"string"}},)j"
            R"j("required":["query"],"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(
                        arguments, "search",
                        {"query", "kind", "lang", "path", "limit", "cursor", "federated"});
                    SearchParams p;
                    p.query = args.require_string("query", 2000);
                    p.kind = args.string("kind", 64).value_or("");
                    p.lang = args.string("lang", 64).value_or("");
                    p.path = args.string("path", 4096).value_or("");
                    p.limit = static_cast<std::size_t>(args.integer("limit", 1, 100).value_or(20));
                    p.offset = args.cursor();
                    render::Frame f = search(env, p);
                    if (args.boolean("federated", false)) {
                        federate(ctx, request, env, f,
                                 [&p](const ToolEnv& other) { return search(other, p); });
                    }
                    return f;
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
