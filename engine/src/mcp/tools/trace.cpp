// `trace_to_symbols`: paste a crash, get the definitions it ran through (F7).
// Each frame that points into the workspace names its enclosing definition
// (with handle) and that definition's callers; frames outside the workspace
// (the runtime, libraries) are counted, not listed one by one.
#include "engine/index/trace.hpp"

#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"

#include <set>
#include <vector>

namespace ulsp::mcp {
namespace {

using analysis::graph::EdgeKind;

constexpr std::size_t max_frames = 60;
constexpr std::size_t max_callers = 5;

bool call_edge(EdgeKind kind) {
    return kind == EdgeKind::calls || kind == EdgeKind::calls_candidate;
}

/// Certain callers, listed; uncertain ones (heuristic, candidate) counted —
/// the default of `relations` and `impact`, whose allow_heuristic lists them.
std::string callers(const indexer::IndexSnapshot& snap, std::uint32_t node) {
    std::string out;
    std::size_t shown = 0;
    std::size_t total = 0;
    std::size_t uncertain = 0;
    for (const auto& e : snap.graph().entity_in(node)) {
        if (!call_edge(e.kind)) {
            continue;
        }
        if (!indexer::certain(e)) {
            ++uncertain;
            continue;
        }
        ++total;
        if (shown < max_callers) {
            out += "    caller: " + detail::node_line(snap, e.node) + detail::provenance(e) + "\n";
            ++shown;
        }
    }
    if (total > shown) {
        out += "    ... " + std::to_string(total - shown) + " more callers\n";
    }
    if (total == 0) {
        out = "    no certain callers in the index\n";
    }
    if (uncertain != 0) {
        out += "    +" + std::to_string(uncertain) +
               " uncertain callers (relations with allow_heuristic lists them)\n";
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
    if (resolved.size() < frames.size()) {
        f.status = "partial";
        f.retry_after_s = 1;
    }
    std::size_t outside = 0;
    std::size_t in_workspace = 0;
    std::size_t listed = 0;
    std::set<std::uint32_t> symbols;
    std::vector<std::string> unlisted; // definitions only frames past the cap reach
    std::string first_handle;
    for (std::size_t i = 0; i < resolved.size(); ++i) {
        const auto& r = resolved[i];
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
        if (!r.symbol) {
            f.body += "    at file level (no enclosing definition)\n";
            continue;
        }
        const std::uint32_t node = snap.row_node(*r.symbol);
        f.body += "    in " + detail::node_line(snap, node) + "\n";
        if (first_handle.empty()) {
            first_handle = indexer::symbol_handle(snap, *r.symbol);
        }
        if (symbols.insert(node).second) {
            f.body += callers(snap, node);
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
    if (outside != 0) {
        f.body += std::to_string(outside) + " frames outside the workspace (runtime, libraries)\n";
    }
    if (frames.empty()) {
        f.status = "not_found";
        f.summary = "no stack frames found (looked for `path:line`, `File \"path\", line N` "
                    "and `at f(File.ext:N)`)";
        return f;
    }
    f.summary = std::to_string(frames.size()) + " frames, " + std::to_string(in_workspace) +
                " in the workspace, " + std::to_string(symbols.size()) + " distinct definitions";
    if (!first_handle.empty()) {
        f.next.push_back("explore " + detail::json_args({{"query", render::quote(first_handle)}}));
    }
    return f;
}

ToolSpec trace_to_symbols_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "trace_to_symbols",
        .description = "Paste a stack trace or crash log (Python, JS/TS, Go, Rust, Java, C/C++ "
                       "sanitizers, compiler errors): each frame in this workspace comes back "
                       "with its enclosing definition, handle and callers.",
        .input_schema = R"j({"type":"object","properties":{)j"
                        R"j("trace":{"type":"string","maxLength":200000},)j"
                        R"j("projectPath":{"type":"string"}},)j"
                        R"j("required":["trace"],"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(arguments, "trace_to_symbols", {"trace"});
                    return trace_to_symbols(env, args.require_string("trace", 200'000));
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
