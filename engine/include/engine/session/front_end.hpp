// A connection's protocol front-end over the shared registry: the same code
// in the daemon (one per socket connection) and in runner mode (one for
// stdio). MCP gets the ADR 0012 code tools (engine/mcp/code_tools.hpp), each
// call routed to the workspace its `projectPath` names (default: the client's
// cwd) and demand-indexed before it answers. LSP gets the text-sync server
// plus `ulsp/status` and `ulsp/settle`, attaching the initialize workspace
// folders on first use.
#ifndef ULSP_ENGINE_SESSION_FRONT_END_HPP
#define ULSP_ENGINE_SESSION_FRONT_END_HPP

#include "engine/mcp/tool_env.hpp"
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
    /// How long a tool call may take, demand indexing included (ADR 0012:
    /// never block on indexing; under dz's 10 s call timeout).
    std::chrono::milliseconds answer_deadline = mcp::default_deadline;
    /// The longest LSP `ulsp/settle` may wait.
    std::chrono::milliseconds settle_deadline{std::chrono::minutes{5}};
};

/// Builds the front-end for `dispatcher`'s protocol.
std::unique_ptr<runner::FrontEnd> make_front_end(rpc::Dispatcher& dispatcher,
                                                 const FrontEndContext& context);

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_FRONT_END_HPP
