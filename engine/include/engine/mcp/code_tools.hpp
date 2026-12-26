// The code tools of ADR 0012, one source file each in engine/src/mcp/tools/.
// Each is a pure answer function over a ToolEnv (what the CLI parity verbs
// call: `ulsp explore`, `ulsp map`, `ulsp sg`) plus a ToolSpec factory that
// reads MCP arguments into it. Names and parameters are a public contract.
//
// Over MCP every call answers from the workspace its `projectPath` names
// (default: the session's root), created and demand-indexed on first use by
// the session's WorkspaceHost (ADR 0015) — the daemon and runner mode alike.
#ifndef ULSP_ENGINE_MCP_CODE_TOOLS_HPP
#define ULSP_ENGINE_MCP_CODE_TOOLS_HPP

#include "engine/index/structural.hpp"
#include "engine/index/symbol_diff.hpp"
#include "engine/mcp/server.hpp"
#include "engine/mcp/tool_args.hpp"
#include "engine/mcp/tool_env.hpp"
#include "engine/render/text_frame.hpp"
#include "engine/session/session.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::mcp {

/// No snapshot to answer from yet: the workspace is still loading.
/// Answered as `isError` with `retry_after`.
class IndexUnavailable final : public core::Error {
public:
    IndexUnavailable(std::string problem, std::string fix, std::chrono::seconds retry_after)
        : core::Error(core::ErrorCode::config, "ulsp index", std::move(problem), std::move(fix)),
          retry_after_(retry_after) {}

    std::chrono::seconds retry_after() const noexcept { return retry_after_; }

private:
    std::chrono::seconds retry_after_;
};

/// What every tool handler shares for the life of one MCP session.
struct ToolContext {
    /// The connection's workspaces: `projectPath` resolves here.
    session::Session* workspaces = nullptr;
    std::shared_ptr<SessionState> session;
    const core::Clock* clock = nullptr;
    std::chrono::milliseconds deadline = default_deadline;
};

/// Resolves the call's workspace, builds the env (demand-indexing what the
/// arguments name, waiting at most the deadline) and renders what `answer`
/// returns. Used by every code tool's handler.
ToolResult run_tool(const ToolContext& ctx, const ToolArgs& args, rpc::RequestContext& request,
                    const std::function<render::Frame(const ToolEnv&)>& answer);

/// The same with a wait of the tool's own (`settle`) in place of the demand-indexing.
ToolResult run_tool(const ToolContext& ctx, const ToolArgs& args, rpc::RequestContext& request,
                    const std::function<session::Answerable(session::WorkspaceHost&)>& prepare,
                    const std::function<render::Frame(const ToolEnv&)>& answer);

/// `federated: true`: `answer` once per other loaded workspace of the process,
/// each from its own snapshot (no merged graph, ADR 0015), every body appended
/// to `frame` under a `## workspace <root>` heading. Found in any of them is `ok`.
void federate(const ToolContext& ctx, const ToolArgs& args, rpc::RequestContext& request,
              const ToolEnv& own, render::Frame& frame,
              const std::function<render::Frame(const ToolEnv&)>& answer);

// --- answers (CLI parity calls these directly) -------------------------------

struct ExploreParams {
    std::string query;
    std::optional<std::size_t> max_files;
    std::optional<std::size_t> budget_chars;
    /// Reference source already sent in this session instead of resending.
    /// Off by default here: dz runs many independent prompts over one session.
    bool dedup = false;
};

render::Frame explore(const ToolEnv& env, const ExploreParams& params);

/// An answer that misses something (Frame::missing) while files are pending is `partial`, and
/// says why: `ok` and `not_found` are about the files as they are. Whether it was one.
bool mark_behind(render::Frame& frame, const indexer::IndexStatus& status);

struct MapParams {
    std::string mode = "repo_map"; // repo_map | architecture | file_tree | unreferenced
    std::vector<std::string> focus;
    std::optional<std::size_t> budget_chars;
};

render::Frame map(const ToolEnv& env, const MapParams& params);

struct PathParams {
    static constexpr std::size_t max_k = 5;

    std::string from;
    std::string to;
    std::uint32_t max_hops = 6;
    std::size_t k = 1;
    bool allow_heuristic = false;
};

/// `path`: the `k` best routes, with the source line of every hop.
render::Frame path(const ToolEnv& env, const PathParams& params);

struct StructuralParams {
    std::string pattern;
    std::string lang;
    std::vector<std::string> paths; // index/path_scope.hpp
    std::size_t limit = 50;
    /// inside / has / not: which matches to keep. Empty: all of them.
    indexer::StructuralRuleSpec rules;
    /// Lists no more than an MCP answer has room for. The CLI lists up to `limit`.
    bool capped = true;
};

struct StructuralAnswer {
    render::Frame frame;
    /// There may be more matches than the ones listed: the limit, the size of an answer or
    /// the deadline cut them.
    bool truncated = false;
};

StructuralAnswer structural_search(const ToolEnv& env, const StructuralParams& params);

/// `trace_to_symbols`: each frame of a pasted stack trace that points into the
/// workspace, with its enclosing definition and that definition's callers.
render::Frame trace_to_symbols(const ToolEnv& env, std::string_view trace);

/// Which deltas an answer lists: [offset, offset + limit). `until` pins the next-page
/// call to the same range of epochs, so a page is never read from a list that changed
/// since (MCP). The CLI lists all (limit SIZE_MAX).
struct ChangesPage {
    std::size_t offset = 0;
    std::size_t limit = SIZE_MAX;
    std::uint64_t until = 0;
};

/// The answer of `changes_since` (and `ulsp changes`): per-definition changes,
/// `since` naming the baseline ("epoch 12", a snapshot directory).
render::Frame symbol_changes(const ToolEnv& env, const std::vector<indexer::SymbolDelta>& deltas,
                             const std::string& since, const ChangesPage& paging);

// --- MCP tool specs ---------------------------------------------------------
// `code_tools` gives each its `projectPath`.

ToolSpec explore_tool(const ToolContext& ctx);
ToolSpec search_tool(const ToolContext& ctx);
ToolSpec symbol_tool(const ToolContext& ctx);
ToolSpec relations_tool(const ToolContext& ctx);
ToolSpec impact_tool(const ToolContext& ctx);
ToolSpec path_tool(const ToolContext& ctx);
ToolSpec map_tool(const ToolContext& ctx);
ToolSpec structural_search_tool(const ToolContext& ctx);
ToolSpec settle_tool(const ToolContext& ctx);
ToolSpec edit_symbol_tool(const ToolContext& ctx);
ToolSpec rename_tool(const ToolContext& ctx);
ToolSpec changes_since_tool(const ToolContext& ctx);
ToolSpec trace_to_symbols_tool(const ToolContext& ctx);

struct CodeToolsOptions {
    std::chrono::milliseconds deadline = default_deadline;
};

/// The whole ADR 0012 tool set over `workspaces`, plus `status` (the process
/// and every workspace it hosts). `workspaces` must outlive the registry.
ToolRegistry code_tools(session::Session& workspaces, const core::Clock& clock,
                        CodeToolsOptions options = {});

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_MCP_CODE_TOOLS_HPP
