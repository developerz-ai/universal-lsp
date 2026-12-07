// A connection's protocol front-end over the shared registry: the same code
// in the daemon (one per socket connection) and in runner mode (one for
// stdio). MCP gets the session tools — `status`, `search`, `symbol`, `settle`
// — each routed to the workspace its `projectPath` names (default: the
// client's cwd), demand-indexed before it answers, with the completeness
// footer on every answer. LSP gets the text-sync server plus `ulsp/status`
// and `ulsp/settle`, attaching the initialize workspace folders on first use.
#ifndef ULSP_ENGINE_SESSION_FRONT_END_HPP
#define ULSP_ENGINE_SESSION_FRONT_END_HPP

#include "engine/mcp/server.hpp"
#include "engine/runner/runner.hpp"
#include "engine/session/session.hpp"

#include <chrono>
#include <filesystem>
#include <memory>

namespace ulsp::session {

struct FrontEndContext {
    WorkspaceRegistry* registry = nullptr;
    const ProcessInfo* process = nullptr;
    /// The client's working directory: the default workspace for MCP.
    std::filesystem::path cwd;
    /// How long a query waits for demand indexing (ADR 0012: never block on indexing).
    std::chrono::milliseconds answer_deadline{8000};
    /// The longest `settle` may wait.
    std::chrono::milliseconds settle_deadline{std::chrono::minutes{5}};
};

/// The MCP tools for `session` (sources: engine/src/session/tools.cpp).
mcp::ToolRegistry session_tools(Session& session, const FrontEndContext& context);

/// Builds the front-end for `dispatcher`'s protocol.
std::unique_ptr<runner::FrontEnd> make_front_end(rpc::Dispatcher& dispatcher,
                                                 const FrontEndContext& context);

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_FRONT_END_HPP
