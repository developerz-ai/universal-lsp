// `changes_since`: what changed per definition since an epoch an earlier
// answer reported (F5): added, removed, signature changed, body changed —
// keyed by the stable symbol key, so a definition moved within its file is no
// change, one moved to another file or scope with its text intact is one
// `moved` line instead of a removal and an addition, and one whose text is
// intact but for its own name is one `renamed` line (index/def_shape.hpp). The
// workspace host records the history (session/change_log.hpp).
#include "engine/mcp/code_tools.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/common.hpp"

#include <array>

namespace ulsp::mcp {
namespace {

using indexer::SymbolChangeKind;

constexpr std::size_t max_listed = 200;

std::string line_of(const indexer::SymbolDelta& d) {
    const auto s = d.after.value_or(d.before.value_or(indexer::SymbolState{}));
    return d.path + ":" + std::to_string(s.line);
}

} // namespace

render::Frame symbol_changes(const ToolEnv& env, const std::vector<indexer::SymbolDelta>& deltas,
                             const std::string& since, const ChangesPage& paging) {
    render::Frame f;
    f.cap = paging.limit == SIZE_MAX ? SIZE_MAX // the CLI: every delta, no budget
                                     : render::resolve_budget(std::nullopt, env.tier());
    // A moved or renamed definition is one line, at its new place: its
    // `removed` half is not listed, its `added` half says where it came from.
    constexpr auto none = static_cast<std::size_t>(-1);
    std::vector<std::size_t> came_from(deltas.size(), none);
    std::vector<bool> left(deltas.size(), false);
    std::vector<bool> renamed(deltas.size(), false);
    const auto moves = indexer::pair_moves(deltas);
    std::size_t renames = 0;
    for (const auto& move : moves) {
        came_from[move.added] = move.removed;
        left[move.removed] = true;
        renamed[move.added] = move.renamed;
        renames += move.renamed ? 1 : 0;
    }
    const std::size_t listed = deltas.size() - moves.size();
    const detail::Page pg = detail::page(listed, paging.offset, paging.limit);
    std::array<std::size_t, 4> counts{};
    std::vector<std::string> signature_handles;
    std::size_t at = 0; // among the listed
    for (std::size_t i = 0; i < deltas.size(); ++i) {
        const auto& d = deltas[i];
        const auto changed = d.change();
        if (!changed || left[i]) {
            continue; // symbol_diff and compose never return an unchanged one
        }
        const std::size_t position = at++;
        const bool shown = position >= pg.begin && position < pg.end;
        if (came_from[i] != none) {
            const auto& old = deltas[came_from[i]];
            if (shown) {
                f.body += std::string(renamed[i] ? "renamed  " : "moved  ") + d.kind + " " +
                          (old.name == d.name ? d.name : old.name + " → " + d.name) + " (" +
                          line_of(old) + " → " + line_of(d) + ") " + d.handle + "\n";
            }
            continue;
        }
        const auto change = *changed;
        ++counts[static_cast<std::size_t>(change)];
        if (change == SymbolChangeKind::signature && signature_handles.size() < 8) {
            signature_handles.push_back(render::quote(d.handle));
        }
        if (shown) {
            f.body += std::string(indexer::to_string(change)) + "  " + d.kind + " " + d.name +
                      " (" + line_of(d) + ")" +
                      (change == SymbolChangeKind::removed ? "" : " " + d.handle) + "\n";
        }
    }
    if (const auto& cursor = pg.next_cursor) {
        f.body += "... " + std::to_string(listed - pg.end) + " more\n";
        f.next.push_back("changes_since " +
                         detail::json_args({{"epoch", paging.epoch_json},
                                            {"until", paging.until_json},
                                            {"cursor", render::quote(*cursor)}}));
    }
    f.summary =
        std::to_string(listed) + " definitions changed since " + since + ": " +
        std::to_string(counts[0]) + " added, " + std::to_string(counts[1]) + " removed, " +
        std::to_string(counts[2]) + " signature, " + std::to_string(counts[3]) + " body" +
        (moves.size() == renames ? "" : ", " + std::to_string(moves.size() - renames) + " moved") +
        (renames == 0 ? "" : ", " + std::to_string(renames) + " renamed");
    if (!signature_handles.empty()) {
        std::string handles = "[";
        for (std::size_t i = 0; i < signature_handles.size(); ++i) {
            handles += (i == 0 ? "" : ",") + signature_handles[i];
        }
        f.next.push_back("impact " + detail::json_args({{"handles", handles + "]"}}));
    }
    return f;
}

ToolSpec changes_since_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "changes_since",
        .description = "What changed per definition since an index epoch (every answer's "
                       "`index: epoch N` line): added, removed, signature changed, body changed, "
                       "moved to another file or scope unchanged, renamed (`renamed  kind "
                       "old → new (old place → new place)`: the text unchanged but for its "
                       "own name; trivial bodies and ambiguous matches stay removed + added). "
                       "A definition moved within its file is not a change. Call `settle` "
                       "first to include writes just made. Signature changes are what "
                       "callers may need to follow.",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("epoch":{"type":"integer","minimum":0,"description":"The baseline epoch, from an earlier answer"},)j"
            R"j("until":{"type":"integer","minimum":0,"description":"The last epoch included; set by a next: line, with cursor"},)j"
            R"j("cursor":{"type":"string","description":"From a previous answer's next: line"},)j"
            R"j("projectPath":{"type":"string"}},)j"
            R"j("required":["epoch"],"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(arguments, "changes_since", {"epoch", "until", "cursor"});
                    const auto epoch = args.integer("epoch", 0, INT64_MAX);
                    if (!epoch) {
                        args.fail("'epoch' is required", "pass the epoch of an earlier answer");
                    }
                    const auto since = static_cast<std::uint64_t>(*epoch);
                    // Bound to the answer's own snapshot (a publish racing this call
                    // is not reported under an older epoch label), or to the `until`
                    // a cursor was issued with: later pages read the same list.
                    const auto until = args.integer("until", 0, INT64_MAX);
                    const auto cursor = args.cursor();
                    if (cursor != 0 && !until) {
                        args.fail("'cursor' needs 'until'",
                                  "repeat the whole next: line of the previous answer");
                    }
                    const auto now =
                        until ? static_cast<std::uint64_t>(*until) : env.snap->status().epoch;
                    if (const auto pending = env.snap->status().pending; !until && pending != 0) {
                        // A partial snapshot is no endpoint: its edits land in the
                        // next complete epoch, and would read as "no change" now.
                        render::Frame f;
                        f.status = "partial";
                        f.retry_after_s = 1;
                        f.summary = "the index is integrating " + std::to_string(pending) +
                                    " changed files; changes are answered between complete epochs";
                        f.next.push_back("settle " + detail::json_args({{"timeout_ms", "8000"}}));
                        return f;
                    }
                    const auto deltas = env.host->changes().since(since, now);
                    if (!deltas) {
                        render::Frame f;
                        f.status = "not_found";
                        const auto oldest = env.host->changes().oldest();
                        f.summary =
                            "no change history for epoch " + std::to_string(since) +
                            (oldest ? " (the history starts at epoch " + std::to_string(*oldest) +
                                          "; it restarts on reload and while files are pending)"
                                    : " (none yet: the index is not complete)");
                        f.next.push_back("settle " + detail::json_args({{"timeout_ms", "8000"}}));
                        return f;
                    }
                    return symbol_changes(
                        env, *deltas, "epoch " + std::to_string(since),
                        {cursor, max_listed, std::to_string(since), std::to_string(now)});
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
