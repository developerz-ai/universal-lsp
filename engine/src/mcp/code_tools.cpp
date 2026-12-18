#include "engine/mcp/code_tools.hpp"

#include "engine/cache/byte_codec.hpp"
#include "engine/session/workspace_host.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace ulsp::mcp {
namespace {

/// How long a caller is told to wait for a workspace that is still loading.
constexpr std::chrono::seconds loading_retry{2};

render::Frame error_frame(const core::Error& e, std::optional<std::chrono::seconds> retry) {
    render::Frame f;
    f.status = "error";
    f.summary = e.problem();
    f.body = "cause: " + e.problem() + "\nfix: " + e.fix() + "\nretry: " +
             (retry ? "after " + std::to_string(retry->count()) + "s, same call"
                    : "after the fix, same call") +
             "\n";
    if (retry) {
        f.retry_after_s = static_cast<unsigned>(retry->count());
    }
    return f;
}

/// `projectPath` (dz contract #1): "" when absent, so the session's root answers.
std::string project_path(const rpc::JsonValue& arguments) {
    if (!arguments.present() || !arguments.is_object()) {
        return {};
    }
    const auto p = arguments.field("projectPath");
    if (!p.present() || p.is_null()) {
        return {};
    }
    if (!p.is_string()) {
        throw BadArgument("call", "'projectPath' must be a string",
                          "pass the repository path, absolute or relative to the working "
                          "directory");
    }
    return std::string(p.as_string());
}

/// A string or the strings of an array; anything else is left to ToolArgs to reject.
void strings_of(const rpc::JsonValue& value, std::vector<std::string>& out) {
    if (!value.present()) {
        return;
    }
    if (value.is_string()) {
        out.emplace_back(value.as_string());
        return;
    }
    if (value.is_array()) {
        for (const auto& item : value.elements()) {
            if (item.is_string()) {
                out.emplace_back(item.as_string());
            }
        }
    }
}

/// What a call names, for demand indexing on a workspace not fully indexed
/// yet (ADR 0015): the symbols and words it asks about, the files it names.
session::Demand demand_of(const rpc::JsonValue& arguments) {
    session::Demand demand;
    if (!arguments.present() || !arguments.is_object()) {
        return demand;
    }
    std::vector<std::string> words;
    for (const std::string_view key :
         {"query", "handle", "name", "handles", "from", "to", "focus", "pattern", "diff"}) {
        strings_of(arguments.field(key), words);
    }
    for (const auto& word : words) {
        demand.query += (demand.query.empty() ? "" : " ") + word;
    }
    for (const std::string_view key : {"file", "paths", "files_ranges"}) {
        strings_of(arguments.field(key), demand.paths);
    }
    return demand;
}

/// What `host` answers `demand` from, or IndexUnavailable while it loads.
session::Answerable prepared(session::WorkspaceHost& host, const session::Demand& demand,
                             const std::stop_token& stop, std::chrono::milliseconds wait) {
    session::Answerable answer = host.prepare(demand, stop, wait);
    if (!answer.snapshot) {
        throw IndexUnavailable("the workspace " + host.root().string() + " is still loading",
                               "retry the call shortly", loading_retry);
    }
    return answer;
}

/// An answer from a snapshot the deadline cut short of what the call needed
/// is partial, never success-shaped (dz contract #3): `not_found` may only be
/// "not indexed yet".
void mark_cut_short(render::Frame& frame) {
    if (frame.status != "ok" && frame.status != "not_found") {
        return;
    }
    frame.status = "partial";
    frame.retry_after_s = 1;
    frame.summary += " (indexing the files this call needs is still running)";
    frame.next.emplace_back("settle {}");
    std::rotate(frame.next.begin(), frame.next.end() - 1, frame.next.end());
}

ToolSpec status_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "status",
        .description =
            "Engine state: version, uptime, mode, and every workspace this process serves "
            "(root, cold/indexing/warm/evicted, cache role, files done and pending, memory, "
            "sessions, last use), with index epoch, symbols and files per language for each "
            "loaded one. Workspaces load on the first call naming them.",
        .input_schema = R"j({"type":"object","properties":{},"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& /*arguments*/, rpc::RequestContext& /*request*/) {
                const session::Session& s = *ctx.workspaces;
                return ToolResult{session::render_status(s.registry(), s.process()), false};
            },
        .meta = {},
    };
}

} // namespace

ToolResult run_tool(const ToolContext& ctx, rpc::RequestContext& request,
                    const std::function<render::Frame(const ToolEnv&)>& answer) {
    try {
        const auto arguments = request.params().field("arguments");
        session::WorkspaceHost& host = ctx.workspaces->workspace(project_path(arguments));
        // The deadline starts before the wait for an index: the whole answer fits in it.
        const Deadline deadline(*ctx.clock, ctx.deadline, request.stop());
        auto before = host.latest();
        const auto ready = prepared(host, demand_of(arguments), request.stop(), ctx.deadline);
        const auto& snap = ready.snapshot;
        const ToolEnv env{snap,
                          host.root(),
                          deadline,
                          ctx.session.get(),
                          &host,
                          host.status().cache_dir,
                          std::move(before)};
        render::Frame frame = answer(env);
        if (ready.timed_out) {
            mark_cut_short(frame);
        }
        if (frame.freshness.empty()) {
            frame.freshness = render::freshness(snap->status());
        }
        return ToolResult{render::render(frame), frame.status == "error"};
    } catch (const core::Cancelled&) {
        throw;
    } catch (const IndexUnavailable& e) {
        return ToolResult{render::render(error_frame(e, e.retry_after())), true};
    } catch (const cache::CacheRejected& e) {
        // This answer met it; the workspace it came from is being rebuilt already.
        return ToolResult{render::render(error_frame(e, loading_retry)), true};
    } catch (const core::Error& e) {
        render::Frame frame = error_frame(e, std::nullopt);
        if (const auto bug = core::how_to_report(e); !bug.empty()) {
            if (auto* log = ctx.workspaces->registry().options().host.log) {
                log->log(core::LogLevel::error, e.what(), {}, e.where());
            }
            frame.body.append(bug).append("\n");
        }
        return ToolResult{render::render(frame), true};
    }
}

void federate(const ToolContext& ctx, rpc::RequestContext& request, const ToolEnv& own,
              render::Frame& frame, const std::function<render::Frame(const ToolEnv&)>& answer) {
    const session::Demand demand = demand_of(request.params().field("arguments"));
    std::size_t asked = 0;
    for (const auto& host : ctx.workspaces->registry().hosts()) {
        if (host.get() == own.host || !host->loaded()) {
            continue;
        }
        ++asked;
        const session::Answerable other =
            host->prepare_if_loaded(demand, request.stop(), ctx.deadline);
        frame.body += "\n## workspace " + host->root().string() + "\n";
        if (!other.snapshot) {
            frame.body += "(still loading)\n";
            continue;
        }
        const ToolEnv env{other.snapshot,           host->root(), own.deadline, nullptr, host.get(),
                          host->status().cache_dir, nullptr};
        const render::Frame part = answer(env);
        frame.body += "index: " + render::freshness(other.snapshot->status()) + "\n" +
                      (part.body.empty() ? part.summary + "\n" : part.body);
    }
    if (asked == 0) {
        frame.body += "\nfederated: no other workspace is loaded in this process\n";
    }
}

ToolRegistry code_tools(session::Session& workspaces, const core::Clock& clock,
                        CodeToolsOptions options) {
    ToolContext ctx;
    ctx.workspaces = &workspaces;
    ctx.session = std::make_shared<SessionState>();
    ctx.clock = &clock;
    ctx.deadline = options.deadline;

    ToolRegistry tools;
    tools.add(explore_tool(ctx));
    tools.add(search_tool(ctx));
    tools.add(symbol_tool(ctx));
    tools.add(relations_tool(ctx));
    tools.add(impact_tool(ctx));
    tools.add(path_tool(ctx));
    tools.add(map_tool(ctx));
    tools.add(structural_search_tool(ctx));
    tools.add(status_tool(ctx));
    tools.add(settle_tool(ctx));
    tools.add(edit_symbol_tool(ctx));
    tools.add(rename_tool(ctx));
    tools.add(changes_since_tool(ctx));
    tools.add(trace_to_symbols_tool(ctx));
    return tools;
}

} // namespace ulsp::mcp
