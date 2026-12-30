// `symbol`: one symbol, every overload of it, with its
// body and the signatures of what it calls, one hop out, so reading it needs
// no second call. With only `file`: the file's outline, signatures only.
#include "engine/core/one_line.hpp"
#include "engine/index/doc_mentions.hpp"
#include "engine/index/history.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/choices.hpp"
#include "engine/session/federation.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <ranges>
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
    bool dedup = false;

    /// `file:name`; a handle says which file by itself.
    std::string named() const {
        return file.empty() || spec.starts_with('#') ? spec : file + ":" + spec;
    }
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

/// `callers: 3 (+2 uncertain), callees: 1, other relations: 4`. Callers and callees are call
/// edges; everything else (a type named, a trait implemented) is counted apart, never as a
/// caller.
std::string use_counts(const indexer::Relations& rel) {
    const auto calls = [](const std::vector<indexer::Related>& all) {
        const auto sure = std::ranges::count_if(all, [](const auto& r) {
            return analysis::graph::is_call(r.edge.kind) && indexer::certain(r.edge);
        });
        const auto any = std::ranges::count_if(
            all, [](const auto& r) { return analysis::graph::is_call(r.edge.kind); });
        return std::pair(static_cast<std::size_t>(sure), static_cast<std::size_t>(any));
    };
    const auto [n_callers, all_callers] = calls(rel.incoming);
    const auto [n_callees, all_callees] = calls(rel.outgoing);
    const auto uncertain = [](std::size_t sure, std::size_t any) {
        return any == sure ? std::string() : " (+" + std::to_string(any - sure) + " uncertain)";
    };
    return "callers: " + std::to_string(n_callers) + (n_callers == 0 ? " proven" : "") +
           uncertain(n_callers, all_callers) + ", callees: " + std::to_string(n_callees) +
           uncertain(n_callees, all_callees) + ", other relations: " +
           std::to_string(rel.incoming.size() + rel.outgoing.size() - all_callers - all_callees) +
           "\n";
}

render::Frame symbol(const ToolEnv& env, const SymbolParams& p) {
    const auto& snap = *env.snap;
    const auto& t = snap.symbols();
    detail::SourceCache sources(snap, env.root);
    render::Frame f;
    f.cap = render::resolve_budget(std::nullopt, env.tier());
    if (p.spec.empty()) {
        const auto file = snap.file_index(p.file);
        if (!file) {
            f.status = "not_found";
            f.summary = "no indexed file \"" + p.file + "\"";
            f.next.push_back({"map", {{"mode", "\"file_tree\""}}});
            return f;
        }
        const auto unread = indexer::why_unread(*snap.files()[*file]);
        if (!unread.empty()) {
            f.summary = p.file + " was not read: " + unread;
            return f;
        }
        f.summary = "outline of " + p.file + ": " +
                    std::to_string(snap.rows_of_file(*file).size()) + " symbols";
        f.body = outline(env, *file, sources);
        return f;
    }
    auto [rows, total, others] = detail::one_symbol(env, p.named(), f, "handle");
    if (rows.empty()) {
        return f;
    }
    f.body += render::which_arity(snap, p.named(), rows, render::About::all);
    const auto places = indexer::places_of(snap, rows);
    rows.resize(total); // the source of what was named, a handle's one place
    if (rows.size() > max_overloads) {
        rows.resize(max_overloads);
    }
    const auto history = indexer::History::for_symbols(env.cache_dir, snap, rows);
    std::size_t remaining = f.cap > 1000 ? f.cap - 1000 : 0;
    // Once for every overload. Half of the time stops it (docs lines are then partial): who uses
    // it is asked after that.
    const auto docs = indexer::doc_mentions(snap, rows, 5, detail::half_the_time(env));
    if (!docs.complete) {
        f.status = "partial";
        f.retry_after_s = 1;
    }
    // What uses a container uses it wherever it is opened, so that is told once, for them all.
    const auto place = [&](indexer::Row row) {
        return std::ranges::find(places, row) != places.end();
    };
    std::vector<std::uint32_t> nodes;
    nodes.reserve(rows.size());
    for (const auto row : rows) {
        if (!place(row)) {
            nodes.push_back(snap.row_node(row));
        }
    }
    constexpr std::size_t uses_wanted = 20;
    const auto scan = detail::name_scan(env, uses_wanted);
    const auto open = indexer::open_uses(snap, nodes, true, scan, indexer::beside_parses);
    const auto told = [&](const std::vector<indexer::Unproven>& all, std::uint32_t node) {
        const auto uses = std::ranges::find(all, node, &indexer::Unproven::node);
        const auto lines =
            uses == all.end()
                ? std::string()
                : render::open_lines(snap, *uses, {.guesses = render::guesses_shown(all)});
        remaining -= std::min(remaining, lines.size()); // the source is what gives way
        return lines;
    };
    if (!places.empty()) {
        const auto all = indexer::nodes_of(snap, places);
        f.body += use_counts(indexer::relations(snap, all, true)) +
                  told(indexer::open_uses_of_one(snap, all, true, scan, indexer::beside_parses),
                       all.front()) +
                  "\n";
    }
    analysis::index::DocReader doc_heads(snap.symbols());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto row = rows[i];
        const auto node = snap.row_node(row);
        const auto v = indexer::view(snap, node);
        f.body += "## " + v.kind + " " + v.name + " (" + v.path + ":" + std::to_string(v.line) +
                  "-" + std::to_string(v.end_line) + ") " + indexer::symbol_handle(snap, row) +
                  "\n";
        if (const auto doc = doc_heads.of(row); !doc.empty()) {
            f.body += "doc: " + core::one_line(std::string(doc)) + "\n";
        }
        const auto rel = indexer::relations(snap, node, true);
        if (!place(row)) {
            f.body += use_counts(rel) + told(open, node);
        }
        f.body += history.describe(indexer::symbol_handle(snap, row), v.path, "");
        f.body += indexer::describe_mentions(docs.rows[i], "");
        const auto& src = sources.get(snap.row_file(row));
        if (p.include_code && src.state() == render::SourceFile::State::fresh) {
            auto key = detail::source_key(snap, row);
            if (p.dedup && env.session != nullptr && env.session->sent(key)) {
                f.body += "(source sent earlier in this session; dedup:false resends it)\n";
            } else {
                bool truncated = false;
                const auto block = render::fenced(src, {{v.line, v.end_line}},
                                                  detail::fence_language(snap, snap.row_file(row)),
                                                  remaining, truncated);
                f.body += block;
                f.sources.push_back({std::move(key), render::numbered(src, v.line, v.end_line)});
                remaining -= std::min(remaining, block.size());
            }
        } else if (p.include_code) {
            f.body += "(source changed on disk since indexing; settle, then ask again)\n";
        }
        if (p.callee_signatures) {
            std::set<std::uint32_t> seen;
            std::vector<indexer::Related> called;
            for (const auto& r : rel.outgoing) {
                if (snap.graph().ref(r.node).row != indexer::kNoIndex &&
                    analysis::graph::is_call(r.edge.kind) && seen.insert(r.node).second) {
                    called.push_back(r);
                }
            }
            std::string callees;
            // The 17 `message`s one guess may mean are one line: they would be all there is room
            // for.
            for (const auto& line :
                 render::by_guess(snap, called) | std::views::take(max_callees)) {
                const auto& r = called[line.front()];
                if (line.size() > 1) {
                    std::vector<std::uint32_t> named;
                    named.reserve(line.size());
                    for (const auto at : line) {
                        named.push_back(called[at].node);
                    }
                    callees +=
                        "- " + render::guess_line(snap, named) + render::provenance(r.edge) + "\n";
                    continue;
                }
                const auto& ref = snap.graph().ref(r.node);
                const auto cv = indexer::view(snap, r.node);
                callees += "- " + cv.name + " (" + cv.path + ":" + std::to_string(cv.line) + ") " +
                           indexer::symbol_handle(snap, ref.row) + render::provenance(r.edge) +
                           " — " + sources.signature(ref.row).value_or(cv.kind) + "\n";
            }
            if (!callees.empty()) {
                f.body += "calls:\n" + callees;
            }
        }
        f.body += "\n";
    }
    f.summary = places.empty() ? std::to_string(total) + (total == 1 ? " symbol" : " symbols") +
                                     " named \"" + p.spec + "\""
                               : render::opened_in(snap, places);
    f.summary += total > rows.size() ? ", first " + std::to_string(rows.size())
                 : !places.empty() && total < places.size()
                     ? ", " + std::to_string(total) + " shown"
                     : "";
    f.next.push_back({"relations",
                      {{"handle", render::quote(indexer::symbol_handle(snap, rows.front()))},
                       {"direction", places.empty() ? "\"callers\"" : "\"references\""}}});
    if (env.session != nullptr) {
        env.session->note_focus({std::string(t.path(rows.front()))});
    }
    return f;
}

} // namespace

ToolSpec symbol_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "symbol",
        .description = "One symbol: its source with line numbers, how many callers and callees it "
                       "has, the signatures of what it calls. A name that several symbols have is "
                       "answered with their handles; `file` alone gives that file's outline.",
        .arguments = {arg::text("handle", "#handle, name, A.b or path:A.b"),
                      arg::text("file", "Only in this file; alone, its outline"),
                      arg::flag("include_code", {}, true), arg::flag("callee_signatures", {}, true),
                      arg::flag("dedup",
                                "Name source already sent this session instead of repeating it"),
                      arg::flag("federated", "Also its uses in the other repositories loaded here "
                                             "that import this one")},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    SymbolParams p;
                    p.spec = args.text("handle");
                    p.file = args.text("file");
                    if (p.spec.empty() && p.file.empty()) {
                        args.fail("'handle' or 'file' is required",
                                  "pass a #handle from search or explore, a name, or a file path");
                    }
                    p.include_code = args.flag("include_code");
                    p.callee_signatures = args.flag("callee_signatures");
                    p.dedup = args.flag("dedup");
                    render::Frame f = symbol(env, p);
                    if (args.flag("federated") && !p.spec.empty()) {
                        const auto rows = detail::meant(*env.snap, p.named()).rows;
                        if (!rows.empty()) {
                            const auto uses = session::federated_uses(
                                ctx.workspaces->registry(), *env.host,
                                std::string(env.snap->symbols().qualified_name(rows.front())),
                                request.stop(), [&env] { return env.deadline.left(); });
                            f.body += "\n" + uses.text;
                            if (!uses.complete) {
                                f.status = "partial";
                                f.retry_after_s = 1;
                            }
                        }
                    }
                    return f;
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
