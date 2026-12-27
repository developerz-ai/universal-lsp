// `search`: ranked symbol search, one line per hit: handle, kind, name,
// path:line, signature. Filters say what is searched, so the total is of what they let
// through; pages via cursor.
#include "engine/index/path_scope.hpp"
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"

namespace ulsp::mcp {
namespace {

struct SearchParams {
    std::string query;
    std::string kind;
    std::string lang;
    /// A file or a directory (index/path_scope.hpp); "": all of the workspace.
    std::string path;
    /// The same question goes to several repositories: a path that one of them lacks is
    /// no mistake.
    bool federated = false;
    std::size_t limit = 20;
    std::size_t offset = 0;
};

render::Frame search(const ToolEnv& env, const SearchParams& p) {
    const auto& snap = *env.snap;
    const auto& t = snap.symbols();
    if (!p.federated) {
        const indexer::PathScope named(env.root, {p.path});
        if (!env.cut_short) { // else the index may lack what is there
            named.require_files(snap);
        }
    }
    const auto place = indexer::path_below(env.root, p.path);
    const auto hits = indexer::every_match(snap, p.query, [&](indexer::Row row) {
        return (p.kind.empty() || analysis::graph::to_string(t.kind[row]) == p.kind) &&
               (p.lang.empty() || t.language(row) == p.lang) && place &&
               indexer::is_within(t.path(row), *place);
    });
    render::Frame f;
    if (hits.empty()) {
        const bool filtered = !p.kind.empty() || !p.lang.empty() || !p.path.empty();
        const bool unread = !snap.status().whole() && // then this is asked again, filters and all
                            indexer::nearest_symbols(snap, p.query, 1).empty();
        f = unread ? detail::not_found(snap, p.query, env.call, "query")
                   : detail::not_found(snap, p.query, {"symbol", {}});
        f.summary =
            "no symbols match \"" + p.query + "\"" + (filtered ? " with these filters" : "");
        return f;
    }
    auto pg = detail::page(hits.size(), p.offset, p.limit);
    detail::SourceCache sources(snap, env.root);
    for (std::size_t i = pg.begin; i < pg.end; ++i) {
        const auto row = hits[i].row;
        const auto v = indexer::view(snap, snap.row_node(row));
        const auto sig = sources.signature(row);
        const std::string line = indexer::symbol_handle(snap, row) + " " + v.kind + " " + v.name +
                                 " " + v.path + ":" + std::to_string(v.line) +
                                 (sig ? "  " + *sig : "") + "\n";
        if (!pg.takes(i, f, line)) {
            break;
        }
        f.body += line;
    }
    f.summary = std::to_string(hits.size()) + " matches for \"" + p.query + "\"; " +
                (pg.begin < pg.end
                     ? "showing " + std::to_string(pg.begin + 1) + "-" + std::to_string(pg.end)
                     : std::string("the cursor is past the last one"));
    if (const auto& cursor = pg.next_cursor) {
        // A page is of one repository: each part of a federated answer offers its own.
        f.next.push_back(env.call.without("federated").with("cursor", render::quote(*cursor)));
    }
    if (pg.begin < pg.end) {
        f.next.push_back(
            {"symbol",
             {{"handle", render::quote(indexer::symbol_handle(snap, hits[pg.begin].row))}}});
    }
    return f;
}

/// What a definition can be, as every answer spells it: the vocabulary's own list.
std::vector<std::string> kinds() {
    using analysis::extract::DefKind;
    std::vector<std::string> out;
    for (int raw = 0; raw <= static_cast<int>(DefKind::route); ++raw) { // route is the last
        out.emplace_back(
            analysis::graph::to_string(analysis::graph::node_kind(static_cast<DefKind>(raw))));
    }
    return out;
}

} // namespace

ToolSpec search_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "search",
        .description =
            "Finds symbols by name or words, best match first. One line each: #handle kind name "
            "path:line signature.",
        .arguments = {arg::required(arg::text("query", {}, 2000)), arg::choice("kind", kinds(), ""),
                      arg::text("lang", "Language id or alias"),
                      arg::text("path", "A file or directory"), detail::limit_argument(100, 20),
                      detail::cursor_argument(),
                      arg::flag("federated", "Also the other repositories loaded here")},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    SearchParams p;
                    p.query = args.text("query");
                    p.kind = args.text("kind");
                    if (args.has("lang")) {
                        p.lang = detail::language_id(*env.snap, "search", args.text("lang"));
                    }
                    p.path = args.text("path");
                    p.federated = args.flag("federated");
                    p.limit = args.count("limit");
                    p.offset = args.cursor();
                    render::Frame f = search(env, p);
                    if (p.federated) {
                        federate(ctx, args, request, env, f,
                                 [&p](const ToolEnv& other) { return search(other, p); });
                    }
                    return f;
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
