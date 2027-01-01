// `trace_to_symbols`: paste a crash, get the definitions it ran through (F7).
// Each frame that points into the workspace names its enclosing definition
// (with handle) and that definition's callers; frames outside the workspace
// (the runtime, libraries) are counted, not listed one by one.
#include "engine/index/trace.hpp"

#include "engine/core/count.hpp"
#include "engine/index/callers.hpp"
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <set>
#include <vector>

namespace ulsp::mcp {
namespace {

constexpr std::size_t max_trace = 200'000;
constexpr std::size_t max_frames = 60;
constexpr std::size_t max_callers = 5;

/// Certain callers, listed; uncertain ones (heuristic, candidate) counted, and listed
/// where no certain one is — the default of `relations` and `impact`. Then what of the name
/// no edge explains (render/uses.hpp), from `open`.
std::string callers(const ToolEnv& env, std::uint32_t node,
                    const std::vector<indexer::Unproven>& open) {
    const auto& snap = *env.snap;
    std::string out;
    std::size_t shown = 0;
    std::size_t total = 0;
    std::size_t uncertain = 0;
    for (const auto& e : indexer::uses_of(snap, node)) {
        if (!analysis::graph::is_call(e.kind)) {
            continue;
        }
        if (!indexer::certain(e)) {
            ++uncertain;
            continue;
        }
        ++total;
        if (shown < max_callers) {
            out += "    caller: " + detail::node_line(snap, e.node) + render::provenance(e) + "\n";
            ++shown;
        }
    }
    if (total > shown) {
        out += "    ... " + std::to_string(total - shown) + " more callers\n";
    }
    // None: nothing the callers listed do not say.
    const auto more = std::ranges::find(open, node, &indexer::Unproven::node);
    const bool guessed = more != open.end() && !more->guesses.empty();
    const bool alone = total == 0 && !guessed; // a zero with one thing to say of it: one line
    if (total == 0) {
        out = "    0 callers proven" +
              (alone && more != open.end()
                   ? ", unexplained: " + render::unexplained(snap, more->uses, max_callers)
                   : "") +
              "\n";
    }
    if (uncertain != 0 && !guessed) {
        out += "    +" + std::to_string(uncertain) + " uncertain callers (listed by " +
               env.written({"relations",
                            {{"handle", render::quote(indexer::symbol_handle(
                                            snap, *indexer::view(snap, node).row))},
                             {"allow_heuristic", "true"}}}) +
               ")\n";
    }
    if (more != open.end() && !alone) {
        out += render::open_lines(snap, *more,
                                  {.indent = "    ",
                                   .guesses = std::min(max_callers, render::guesses_shown(open)),
                                   .places = max_callers});
    }
    return out;
}

/// What shows that the file is not the text that the frame is of; "" for nothing. A name that the
/// file does not have shows only that it may not be (`perhaps`): a runtime has names of its own.
struct Misfit {
    std::string said;
    bool perhaps = false;
};

Misfit misfit(const indexer::IndexSnapshot& snap, const indexer::ResolvedFrame& r) {
    using Named = indexer::ResolvedFrame::Named;
    Misfit out;
    if (r.lines != 0) {
        out.said =
            "    not the text that ran: the file has " + core::counted(r.lines, "line") + "\n";
    }
    if (r.named == Named::nowhere) {
        out.perhaps = r.lines == 0;
        out.said += "    the trace says `" + r.frame.function +
                    "`, as no definition of this file is called: it may not be the text that ran\n";
    } else if (r.named == Named::elsewhere && r.at_line) {
        out.said += "    not the text that ran: the trace says `" + r.frame.function +
                    "`, and at that line is " + detail::node_line(snap, snap.row_node(*r.at_line)) +
                    "\n";
    } else if (r.named == Named::elsewhere && r.lines == 0) {
        out.said += "    not the text that ran: the trace says `" + r.frame.function +
                    "`, and that line is in no definition\n";
    }
    return out;
}

} // namespace

render::Frame trace_to_symbols(const ToolEnv& env, std::string_view trace) {
    const auto& snap = *env.snap;
    render::Frame f;
    f.cap = render::resolve_budget(std::nullopt, env.tier());
    const auto frames = indexer::parse_trace(trace);
    const auto resolved =
        indexer::resolve_trace(snap, env.root, frames, [&] { return env.deadline.passed(); });
    const std::size_t late = frames.size() - resolved.size(); // nobody knows where these are
    if (late != 0) {
        f.status = "partial";
        f.retry_after_s = 1;
    }
    std::vector<std::uint32_t> nodes;
    for (const auto& r : resolved) {
        if (r.symbol && !r.ambiguous && nodes.size() < max_frames) {
            nodes.push_back(snap.row_node(*r.symbol));
        }
    }
    std::ranges::sort(nodes);
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    const auto open =
        indexer::open_uses(snap, nodes, true, detail::name_scan(env, 20), indexer::beside_parses);
    std::size_t outside = 0;
    std::size_t in_workspace = 0;
    std::size_t listed = 0;
    std::size_t misfits = 0; // of these, not of their file as it is
    std::size_t doubted = 0; // and of these nobody knows
    std::set<std::uint32_t> symbols;
    std::vector<std::string> unlisted; // definitions only frames past the cap reach
    std::string first_handle;
    std::set<std::string> unindexed;
    for (std::size_t i = 0; i < resolved.size(); ++i) {
        const auto& r = resolved[i];
        if (r.unindexed) {
            unindexed.insert(r.frame.path + ":" + std::to_string(r.frame.line));
            continue;
        }
        if (!r.file) {
            ++outside; // counted, never listed: the cap is for workspace frames
            continue;
        }
        ++in_workspace;
        if (listed++ >= max_frames) {
            // Past the display cap: counted, and named in the "more" line.
            if (!r.ambiguous && r.symbol) {
                const std::uint32_t node = snap.row_node(*r.symbol);
                if (symbols.insert(node).second) {
                    unlisted.push_back(indexer::symbol_handle(snap, *r.symbol));
                }
            }
            continue;
        }
        // An ambiguous frame cites what the trace wrote, never one candidate.
        const std::string& path = r.ambiguous ? r.frame.path : snap.files()[*r.file]->path;
        f.body +=
            "frame " + std::to_string(i + 1) + " (trace line " +
            std::to_string(r.frame.trace_line) + "): " + path + ":" + std::to_string(r.frame.line) +
            (r.suffix_only ? " (matched `" + r.frame.path + "` by its trailing path)" : "") + "\n";
        if (r.ambiguous) {
            f.body += "    `" + r.frame.path + "` names more than one indexed file; " +
                      "paste the trace with its directories\n";
            continue;
        }
        const auto [told, perhaps] = misfit(snap, r);
        doubted += perhaps ? 1U : 0U;
        misfits += told.empty() || perhaps ? 0U : 1U;
        f.body += told;
        if (!r.symbol) {
            f.body += r.lines != 0 ? "" : "    at file level (no enclosing definition)\n";
            continue;
        }
        const std::uint32_t node = snap.row_node(*r.symbol);
        f.body += "    in " + detail::node_line(snap, node) + "\n";
        if (first_handle.empty()) {
            first_handle = indexer::symbol_handle(snap, *r.symbol);
        }
        if (symbols.insert(node).second) {
            f.body += callers(env, node, open);
        } else {
            f.body += "    (callers listed above)\n";
        }
    }
    if (listed > max_frames) {
        f.body += "... " + std::to_string(listed - max_frames) + " more workspace frames";
        for (std::size_t i = 0; i < unlisted.size(); ++i) {
            f.body += (i == 0 ? "; new definitions there: " : ", ") + unlisted[i];
        }
        f.body += "\n";
    }
    std::size_t named = 0;
    for (const auto& place : unindexed) {
        if (named++ < max_callers) {
            f.body += "not indexed, though in the workspace: " + place + "\n";
        }
    }
    if (named > max_callers) {
        f.body += "... " + std::to_string(named - max_callers) + " more not indexed\n";
    }
    if (outside != 0) {
        f.body += std::to_string(outside) + " frames outside the workspace (runtime, libraries)\n";
    }
    if (late != 0) {
        f.body += "the deadline came before the last " + core::counted(late, "frame") +
                  ": where they are was not looked for\n";
    }
    if (frames.empty()) {
        f.status = "not_found";
        f.summary = "no stack frames found (looked for `path:line`, `File \"path\", line N` "
                    "and `at f(File.ext:N)`)";
        return f;
    }
    if (in_workspace == 0) {
        f.status = f.status == "partial" ? f.status : "not_found";
    }
    f.summary =
        std::to_string(frames.size()) + " frames, " + std::to_string(in_workspace) +
        " in the workspace, " + std::to_string(symbols.size()) + " distinct definitions" +
        (unindexed.empty() ? "" : ", " + std::to_string(unindexed.size()) + " not indexed") +
        (misfits == 0 ? "" : ", " + std::to_string(misfits) + " not of its file as it is") +
        (doubted == 0 ? "" : ", " + std::to_string(doubted) + " perhaps not of its file as it is") +
        (late == 0 ? "" : ", " + std::to_string(late) + " not looked at in time");
    if (!first_handle.empty()) {
        f.next.push_back({"explore", {{"query", render::quote(first_handle)}}});
    }
    return f;
}

ToolSpec trace_to_symbols_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "trace_to_symbols",
        .description = "Maps a stack trace, sanitizer report or compiler error to this code: each "
                       "frame that is in it, with its definition, #handle and callers.",
        .arguments = {arg::required(arg::text("trace", "The text as printed", max_trace))},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    return trace_to_symbols(env, args.text("trace"));
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
