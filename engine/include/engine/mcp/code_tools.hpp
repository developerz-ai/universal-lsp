// The code tools of ADR 0012, one source file each in engine/src/mcp/tools/.
// Each is a pure answer function over a ToolEnv (what the CLI parity verbs
// call: `ulsp explore`, `ulsp map`, `ulsp sg`) plus a ToolSpec factory that
// reads MCP arguments into it. Names and parameters are a public contract.
#ifndef ULSP_ENGINE_MCP_CODE_TOOLS_HPP
#define ULSP_ENGINE_MCP_CODE_TOOLS_HPP

#include "engine/mcp/index_host.hpp"
#include "engine/mcp/server.hpp"
#include "engine/mcp/tool_args.hpp"
#include "engine/mcp/tool_env.hpp"
#include "engine/render/text_frame.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::mcp {

/// What every tool handler shares for the life of one MCP session.
struct ToolContext {
    std::shared_ptr<IndexHost> host;
    std::shared_ptr<SessionState> session;
    const core::Clock* clock = nullptr;
    std::chrono::milliseconds deadline = default_deadline;
    /// One line per write-tool call (gold-standards write safety): tool,
    /// target, apply/preview, outcome.
    std::function<void(const std::string&)> audit;
};

/// Builds the env (waiting at most the deadline for an index) and renders
/// what `answer` returns. Used by every read tool's handler.
ToolResult run_tool(const ToolContext& ctx, rpc::RequestContext& request,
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

struct MapParams {
    std::string mode = "repo_map"; // repo_map | architecture | file_tree
    std::vector<std::string> focus;
    std::optional<std::size_t> budget_chars;
};

render::Frame map(const ToolEnv& env, const MapParams& params);

struct StructuralParams {
    std::string pattern;
    std::string lang;
    std::vector<std::string> paths;
    std::size_t limit = 50;
};

render::Frame structural_search(const ToolEnv& env, const StructuralParams& params);

// --- MCP tool specs ---------------------------------------------------------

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

/// The `status` tool's index lines.
std::string index_status(IndexHost& host);

struct CodeToolsOptions {
    IndexHostOptions host;
    std::chrono::milliseconds deadline = default_deadline;
};

/// The whole ADR 0012 tool set over one IndexHost.
ToolRegistry code_tools(const core::Clock& clock, CodeToolsOptions options);

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_MCP_CODE_TOOLS_HPP
