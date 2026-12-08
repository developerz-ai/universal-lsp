#include "engine/mcp/code_tools.hpp"

#include "engine/index/index_stats.hpp"
#include "engine/mcp/tools.hpp"

#include <fstream>
#include <system_error>

namespace ulsp::mcp {
namespace {

namespace fs = std::filesystem;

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

/// `projectPath` (dz contract #1) may only name the workspace this server serves.
void check_project(const rpc::JsonValue& arguments, const fs::path& root) {
    if (!arguments.present() || !arguments.is_object()) {
        return;
    }
    const auto p = arguments.field("projectPath");
    if (!p.present() || p.is_null()) {
        return;
    }
    if (!p.is_string()) {
        throw BadArgument("call", "'projectPath' must be a string", "pass the workspace path");
    }
    std::error_code ec;
    const fs::path want = fs::weakly_canonical(fs::path(p.as_string()), ec);
    const auto rel = want.lexically_relative(root);
    if (ec || rel.empty() || *rel.begin() == "..") {
        throw BadArgument("call",
                          "projectPath '" + std::string(p.as_string()) +
                              "' is outside the workspace this server serves (" + root.string() +
                              ")",
                          "omit projectPath, or start a server in that project");
    }
}

#if defined(__linux__)
std::string rss() {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.starts_with("VmRSS:")) {
            return line.substr(6).erase(0, line.substr(6).find_first_not_of(" \t"));
        }
    }
    return "unknown";
}
#else
std::string rss() {
    return "unknown";
}
#endif

} // namespace

ToolResult run_tool(const ToolContext& ctx, rpc::RequestContext& request,
                    const std::function<render::Frame(const ToolEnv&)>& answer) {
    try {
        check_project(request.params().field("arguments"), ctx.host->root());
        // The deadline starts before the wait for an index: the whole answer fits in it.
        const Deadline deadline(*ctx.clock, ctx.deadline, request.stop());
        const auto snap = ctx.host->snapshot(ctx.deadline);
        const ToolEnv env{snap, ctx.host->root(), deadline, ctx.session.get()};
        render::Frame frame = answer(env);
        if (frame.freshness.empty()) {
            frame.freshness = render::freshness(snap->status());
        }
        return ToolResult{render::render(frame), frame.status == "error"};
    } catch (const core::Cancelled&) {
        throw;
    } catch (const IndexUnavailable& e) {
        return ToolResult{render::render(error_frame(e, e.retry_after())), true};
    } catch (const core::Error& e) {
        return ToolResult{render::render(error_frame(e, std::nullopt)), true};
    }
}

std::string index_status(IndexHost& host) {
    constexpr std::chrono::seconds patience{2};
    indexer::SnapshotPtr snap;
    try {
        snap = host.snapshot(patience);
    } catch (const IndexUnavailable& e) {
        if (!e.retry_after()) {
            throw; // missing or unusable: isError with the fix
        }
        return "root: " + host.root().string() + "\nindex: loading\nnext: status {} in " +
               std::to_string(e.retry_after()->count()) + "s\n";
    }
    const auto& st = snap->status();
    const auto stats = indexer::index_stats(*snap);
    std::string out =
        "root: " + host.root().string() + "\ncache_dir: " + host.cache_dir().string() +
        "\nindex: " + render::freshness(st) + "\nfiles: " + std::to_string(stats.files) +
        "\nsymbols: " + std::to_string(stats.symbols) + "\nedges: " + std::to_string(stats.edges) +
        "\nworkspace_files: " + std::to_string(st.workspace_files) +
        "\nparse_errors: " + std::to_string(stats.parse_errors) +
        "\nunparsed: " + std::to_string(stats.unparsed) +
        "\nfailed: " + std::to_string(stats.failed) + "\n";
    out += "languages:\n";
    for (const auto& [name, l] : stats.languages) {
        out += "  " + name + ": " + std::to_string(l.files) + " files, " +
               std::to_string(l.symbols) + " symbols, " + std::to_string(l.parse_errors) +
               " with parse errors, " + std::to_string(l.unparsed) + " not parsed, " +
               std::to_string(l.failed) + " failed\n";
    }
    constexpr std::size_t listed = 10;
    if (!stats.failures.empty()) {
        out += "failed:\n";
        for (std::size_t i = 0; i < stats.failures.size() && i < listed; ++i) {
            out += "  " + stats.failures[i].path + ": " + stats.failures[i].reason + "\n";
        }
        if (stats.failures.size() > listed) {
            out += "  +" + std::to_string(stats.failures.size() - listed) + " more\n";
        }
    }
    if (!st.pending.empty()) {
        out += "pending:\n";
        for (std::size_t i = 0; i < st.pending.size() && i < listed; ++i) {
            out += "  " + st.pending[i] + "\n";
        }
        if (st.pending.size() > listed) {
            out += "  +" + std::to_string(st.pending.size() - listed) + " more\n";
        }
    }
    out += "watch: " + host.watch_kind() + "\nrss: " + rss() + "\n";
    out += st.pending.empty() ? "" : "next: settle {}\n";
    return out;
}

ToolRegistry code_tools(const core::Clock& clock, CodeToolsOptions options) {
    options.host.clock = &clock;
    ToolContext ctx;
    ctx.host = std::make_shared<IndexHost>(std::move(options.host));
    ctx.session = std::make_shared<SessionState>();
    ctx.clock = &clock;
    ctx.deadline = options.deadline;
    ctx.audit = [host = ctx.host](const std::string& line) { host->audit(line); };

    ToolRegistry tools;
    tools.add(explore_tool(ctx));
    tools.add(search_tool(ctx));
    tools.add(symbol_tool(ctx));
    tools.add(relations_tool(ctx));
    tools.add(impact_tool(ctx));
    tools.add(path_tool(ctx));
    tools.add(map_tool(ctx));
    tools.add(structural_search_tool(ctx));
    tools.add(status_tool(clock, [host = ctx.host] { return index_status(*host); }));
    tools.add(settle_tool(ctx));
    tools.add(edit_symbol_tool(ctx));
    tools.add(rename_tool(ctx));
    return tools;
}

} // namespace ulsp::mcp
