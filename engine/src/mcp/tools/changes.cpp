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

#include <algorithm>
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
    // " #handle"; nothing for a definition gone again since the `until` of a page.
    const auto handle = [&](const indexer::SymbolDelta& d) {
        const auto h = indexer::symbol_handle(*env.snap, d.path, d.key);
        return h.empty() ? h : " " + h;
    };
    const std::size_t listed = deltas.size() - moves.size();
    detail::Page pg = detail::page(listed, paging.offset, paging.limit);
    const auto add = [&](std::size_t position, const std::string& line) {
        if (pg.takes(position, f, line)) {
            f.body += line;
        }
    };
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
                add(position, std::string(renamed[i] ? "renamed  " : "moved  ") + d.kind + " " +
                                  (old.name == d.name ? d.name : old.name + " → " + d.name) + " (" +
                                  line_of(old) + " → " + line_of(d) + ")" + handle(d) + "\n");
            }
            continue;
        }
        const auto change = *changed;
        ++counts[static_cast<std::size_t>(change)];
        if (change == SymbolChangeKind::signature && signature_handles.size() < 8) {
            if (const auto h = indexer::symbol_handle(*env.snap, d.path, d.key); !h.empty()) {
                signature_handles.push_back(h);
            }
        }
        if (shown) {
            add(position, std::string(indexer::to_string(change)) + "  " + d.kind + " " + d.name +
                              " (" + line_of(d) + ")" +
                              (change == SymbolChangeKind::removed ? "" : handle(d)) + "\n");
        }
    }
    if (const auto& cursor = pg.next_cursor) {
        f.body += "... " + std::to_string(listed - pg.end) + " more\n";
        f.next.push_back(env.call.with("until", std::to_string(paging.until))
                             .with("cursor", render::quote(*cursor)));
    }
    f.summary =
        std::to_string(listed) + " definitions changed since " + since + ": " +
        std::to_string(counts[0]) + " added, " + std::to_string(counts[1]) + " removed, " +
        std::to_string(counts[2]) + " signature, " + std::to_string(counts[3]) + " body" +
        (moves.size() == renames ? "" : ", " + std::to_string(moves.size() - renames) + " moved") +
        (renames == 0 ? "" : ", " + std::to_string(renames) + " renamed");
    if (!signature_handles.empty()) {
        f.next.push_back(detail::impact_of(signature_handles));
    }
    return f;
}

ToolSpec changes_since_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "changes_since",
        .description = "The definitions that changed since an epoch: added, removed, renamed, "
                       "moved, signature changed (callers may have to follow) or body changed. "
                       "Includes what was just written once `settle` has answered.",
        .arguments = {arg::required(arg::integer("epoch", 0, INT64_MAX, std::nullopt,
                                                 "From the `index: epoch N` line of an answer")),
                      arg::integer("until", 0, INT64_MAX, std::nullopt,
                                   "From a next: line, with cursor"),
                      detail::cursor_argument()},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    const auto since =
                        static_cast<std::uint64_t>(args.optional_integer("epoch").value());
                    // Bound to the answer's own snapshot (a publish racing this call
                    // is not reported under an older epoch label), or to the `until`
                    // a cursor was issued with: later pages read the same list.
                    const auto until = args.optional_integer("until");
                    const auto cursor = args.cursor();
                    if (cursor != 0 && !until) {
                        args.fail("'cursor' needs 'until'",
                                  "repeat the whole next: line of the previous answer");
                    }
                    const auto now =
                        until ? static_cast<std::uint64_t>(*until) : env.snap->status().epoch;
                    const auto unknown = [&](std::uint64_t epoch) {
                        return env.session != nullptr && !env.session->knows_epoch(env.root, epoch);
                    };
                    if (const bool from = unknown(since); from || (until && unknown(now))) {
                        render::Frame f;
                        f.status = "not_found";
                        f.summary = "no change history for epoch " +
                                    std::to_string(from ? since : now) +
                                    ": it is of the daemon before this one";
                        f.next.push_back({"settle", {{"timeout_ms", "8000"}}});
                        return f;
                    }
                    if (const auto pending = env.snap->status().pending; !until && pending != 0) {
                        // A partial snapshot is no endpoint: its edits land in the
                        // next complete epoch, and would read as "no change" now.
                        render::Frame f;
                        f.status = "partial";
                        f.retry_after_s = 1;
                        f.summary = "the index is integrating " + std::to_string(pending) +
                                    " changed files; changes are answered between complete epochs";
                        f.next.push_back({"settle", {{"timeout_ms", "8000"}}});
                        return f;
                    }
                    if (const auto reached = env.snap->status().epoch;
                        since > reached || now > reached) {
                        render::Frame f; // maybe of a server that ran before this one
                        f.status = "not_found";
                        f.summary = "no change history for epoch " +
                                    std::to_string(std::max(since, now)) +
                                    ": this server's index is at " + std::to_string(reached);
                        f.next.push_back({"status", {}});
                        return f;
                    }
                    if (since > now) {
                        args.fail("'until' is before 'epoch'", "pass until >= epoch");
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
                        f.next.push_back({"settle", {{"timeout_ms", "8000"}}});
                        return f;
                    }
                    return symbol_changes(env, *deltas, "epoch " + std::to_string(since),
                                          {cursor, max_listed, now});
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
