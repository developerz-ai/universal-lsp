// A connection's protocol front-end over the shared registry: the same code
// in the daemon (one per socket connection) and in runner mode (one for
// stdio). MCP gets the ADR 0012 code tools (engine/mcp/code_tools.hpp), each
// call routed to the workspace its `projectPath` names (default: the client's
// cwd) and demand-indexed before it answers. LSP gets the index backend
// (engine/lsp/index_backend.hpp), its workspace folders leased from the same
// session, so an editor and an agent on one root share one index.
#ifndef ULSP_ENGINE_SESSION_FRONT_END_HPP
#define ULSP_ENGINE_SESSION_FRONT_END_HPP

#include "engine/mcp/tool_env.hpp"
#include "engine/runner/runner.hpp"
#include "engine/session/session.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>

namespace ulsp::session {

struct FrontEndContext {
    WorkspaceRegistry* registry = nullptr;
    const ProcessInfo* process = nullptr;
    /// The client's working directory: the default workspace for MCP.
    std::filesystem::path cwd;
    /// How long a tool call may take, demand indexing included (ADR 0012:
    /// never block on indexing; under dz's 10 s call timeout).
    std::chrono::milliseconds answer_deadline = mcp::default_deadline;
    /// The session began at another daemon, which is gone.
    bool resumed = false;
};

/// The interactive pool's queue for the workspace `root` names (ADR 0023): the
/// path without `.` and doubled or trailing slashes. The I/O thread computes it
/// for every message, so it never asks the disk: `..` stays as spelled (after a
/// symlink only the disk knows its parent), and a root spelled through a
/// symlink or `..` is a queue of its own. Exposed for its tests.
std::string queue_of(const std::filesystem::path& root);

/// Builds the front-end for `dispatcher`'s protocol.
std::unique_ptr<runner::FrontEnd> make_front_end(rpc::Dispatcher& dispatcher,
                                                 const FrontEndContext& context);

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_FRONT_END_HPP
