// `symbol`: one symbol — every overload of an ambiguous name — with its
// body and the signatures of what it calls, one hop out, so reading it needs
// no second call. With only `file`: the file's outline, signatures only.
#include "engine/index/doc_mentions.hpp"
#include "engine/index/history.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/session/federation.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <set>

namespace ulsp::mcp {
namespace {

constexpr std::size_t max_overloads = 10;
constexpr std::size_t max_callees = 15;

struct SymbolParams {
    std::string spec;
    std::string file;
    bool include_code = true;
    bool callee_signatures = true;
    bool dedup = true;
};

std::string outline(const ToolEnv& env, std::uint32_t file, detail::SourceCache& sources) {
    const auto& snap = *env.snap;
    const auto& t = snap.symbols();
    std::string out;
    for (const auto row : snap.rows_of_file(file)) {
        std::string indent;
        for (auto p = t.parent[row]; p != analysis::index::SymbolTable::kNoRow; p = t.parent[p]) {
            indent += "  ";
        }
        const auto v = indexer::view(snap, snap.row_node(row));
        out += indent + std::to_string(v.line) + "  " +
               sources.signature(row).value_or(v.kind + " " + v.name) + "  " +
               indexer::symbol_handle(snap, row) + "\n";
    }
    return out;
}

render::Frame symbol(const ToolEnv& env, const SymbolParams& p) {
    const auto& snap = *env.snap;
    const auto& t = snap.symbols();
    detail::SourceCache sources(snap, env.root);
    render::Frame f;
    const auto history =
        env.cache_dir.empty() ? indexer::History{} : indexer::History::load(env.cache_dir);
    f.cap = render::resolve_budget(std::nullopt, env.tier());
    if (p.spec.empty()) {
        const auto file = snap.file_index(p.file);
        if (!file) {
            f.status = "not_found";
            f.summary = "no indexed file \"" + p.file + "\"";
            f.next.push_back("map " + detail::json_args({{"mode", "\"file_tree\""}}));
            return f;
        }
        f.summary = "outline of " + p.file + ": " +
                    std::to_string(snap.rows_of_file(*file).size()) + " symbols";
        f.body = outline(env, *file, sources);
        return f;
    }
    auto rows = detail::lookup(snap, p.file.empty() ? p.spec : p.file + ":" + p.spec);
    if (rows.empty()) {
        return detail::not_found(snap, p.spec, "symbol");
    }
    const std::size_t total = rows.size();
    if (rows.size() > max_overloads) {
        rows.resize(max_overloads);
    }
    std::size_t remaining = f.cap > 1000 ? f.cap - 1000 : 0;
    // Once for every overload; the deadline stops it (docs lines are then partial).
    const auto docs =
        indexer::load_doc_spans(snap, env.root, [&] { return env.deadline.passed(); });
    if (!docs.complete) {
        f.status = "partial";
        f.retry_after_s = 1;
    }
    for (const auto row : rows) {
        const auto node = snap.row_node(row);
        const auto v = indexer::view(snap, node);
        f.body += "## " + v.kind + " " + v.name + " (" + v.path + ":" + std::to_string(v.line) +
                  "-" + std::to_string(v.end_line) + ") " + indexer::symbol_handle(snap, row) +
                  "\n";
        if (const auto doc = t.doc_head(row); !doc.empty()) {
            f.body += "doc: " + std::string(doc) + "\n";
        }
        const auto rel = indexer::relations(snap, node, true);
        // Callers and callees are call edges; everything else (a type named,
        // a trait implemented) is counted apart, never as a caller.
        const auto calls = [](const std::vector<indexer::Related>& all) {
            return static_cast<std::size_t>(
                std::count_if(all.begin(), all.end(),
                              [](const auto& r) { return analysis::graph::is_call(r.edge.kind); }));
        };
        const std::size_t n_callers = calls(rel.incoming);
        const std::size_t n_callees = calls(rel.outgoing);
        f.body +=
            "callers: " + std::to_string(n_callers) + ", callees: " + std::to_string(n_callees) +
            ", other relations: " +
            std::to_string(rel.incoming.size() + rel.outgoing.size() - n_callers - n_callees) +
            "\n";
        f.body += history.describe(indexer::symbol_handle(snap, row), v.path, "");
        f.body += indexer::describe_mentions(indexer::doc_mentions(docs, snap, row, 5), "");
        const auto& src = sources.get(snap.row_file(row));
        if (p.include_code && src.state() == render::SourceFile::State::fresh) {
            const std::string key = v.path + ":" + std::to_string(v.line) + "-" +
                                    std::to_string(v.end_line) + "@" +
                                    std::to_string(snap.files()[snap.row_file(row)]->content.low);
            if (p.dedup && env.session != nullptr && env.session->seen(key)) {
                f.body += "(source sent earlier in this session; dedup:false resends it)\n";
            } else {
                bool truncated = false;
                const auto block = render::fenced(src, {{v.line, v.end_line}},
                                                  detail::fence_language(snap, snap.row_file(row)),
                                                  remaining, truncated);
                f.body += block;
                remaining -= std::min(remaining, block.size());
            }
        } else if (p.include_code) {
            f.body += "(source changed on disk since indexing; settle, then ask again)\n";
        }
        if (p.callee_signatures) {
            std::set<std::uint32_t> seen;
            std::string callees;
            for (const auto& r : rel.outgoing) {
                const auto& ref = snap.graph().ref(r.node);
                if (ref.row == indexer::kNoIndex || !analysis::graph::is_call(r.edge.kind) ||
                    !seen.insert(r.node).second || seen.size() > max_callees) {
                    continue;
                }
                const auto cv = indexer::view(snap, r.node);
                callees += "- " + cv.name + " (" + cv.path + ":" + std::to_string(cv.line) + ") " +
                           indexer::symbol_handle(snap, ref.row) + detail::provenance(r.edge) +
                           " — " + sources.signature(ref.row).value_or(cv.kind) + "\n";
            }
            if (!callees.empty()) {
                f.body += "calls:\n" + callees;
            }
        }
        f.body += "\n";
    }
    f.summary = std::to_string(total) + (total == 1 ? " symbol" : " symbols") + " named \"" +
                p.spec + "\"" +
                (total > rows.size() ? ", first " + std::to_string(rows.size()) : "");
    f.next.push_back(
        "relations " +
        detail::json_args({{"handle", render::quote(indexer::symbol_handle(snap, rows.front()))},
                           {"direction", "\"callers\""}}));
    if (env.session != nullptr) {
        env.session->note_focus({std::string(t.path(rows.front()))});
    }
    return f;
}

} // namespace

ToolSpec symbol_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "symbol",
        .description = "One symbol by #handle or name (every overload of an ambiguous name), "
                       "with its line-numbered body and the signatures of what it calls. With "
                       "only `file`: that file's outline, signatures only.",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("handle":{"type":"string","description":"#handle, name, A.b or path:A.b"},)j"
            R"j("name":{"type":"string","description":"Same as handle"},)j"
            R"j("file":{"type":"string","description":"Restrict to this file; alone: its outline"},)j"
            R"j("include_code":{"type":"boolean","description":"Default true"},)j"
            R"j("callee_signatures":{"type":"boolean","description":"Default true"},)j"
            R"j("dedup":{"type":"boolean","description":"Reference source already sent this session (default true)"},)j"
            R"j("federated":{"type":"boolean","description":"Add its uses in the other loaded workspaces that import this one's package (default false)"},)j"
            R"j("projectPath":{"type":"string"}},"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(arguments, "symbol",
                                        {"handle", "name", "file", "include_code",
                                         "callee_signatures", "dedup", "federated"});
                    SymbolParams p;
                    p.spec = args.string("handle", 1000)
                                 .value_or(args.string("name", 1000).value_or(""));
                    p.file = args.string("file", 4096).value_or("");
                    if (p.spec.empty() && p.file.empty()) {
                        args.fail("one of 'handle', 'name' or 'file' is required",
                                  "pass a #handle from search/explore, a name, or a file path");
                    }
                    p.include_code = args.boolean("include_code", true);
                    p.callee_signatures = args.boolean("callee_signatures", true);
                    p.dedup = args.boolean("dedup", true);
                    render::Frame f = symbol(env, p);
                    if (args.boolean("federated", false) && !p.spec.empty()) {
                        const auto rows = detail::lookup(
                            *env.snap, p.file.empty() ? p.spec : p.file + ":" + p.spec);
                        if (!rows.empty()) {
                            f.body +=
                                "\n" +
                                session::federated_uses(
                                    ctx.workspaces->registry(), *env.host,
                                    std::string(env.snap->symbols().qualified_name(rows.front())),
                                    request.stop(), ctx.deadline);
                        }
                    }
                    return f;
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
