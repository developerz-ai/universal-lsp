// Runner mode (ADR 0013): the engine in-process, one session over a byte
// stream, gone when the stream or the parent is. No socket, no detached
// process, no file outside the cache dir.
#ifndef ULSP_ENGINE_RUNNER_RUNNER_HPP
#define ULSP_ENGINE_RUNNER_RUNNER_HPP

#include "engine/core/clock.hpp"
#include "engine/core/log.hpp"
#include "engine/lsp/server.hpp"
#include "engine/mcp/server.hpp"
#include "engine/rpc/session.hpp"

#include <functional>
#include <span>
#include <string_view>

namespace ulsp::runner {

/// Builds the MCP tool set for one session. The tools that answer from an
/// index live above the engine (ulsp_index), so the binary hands them in.
using ToolsFactory = std::function<mcp::ToolRegistry(const core::Clock& clock)>;

/// Builds the LSP backend for one session, likewise from above the engine.
/// Empty: the LSP session is lifecycle and text sync alone.
using BackendFactory = std::function<std::unique_ptr<lsp::Backend>(const core::Clock& clock)>;

#if !defined(_WIN32)
/// Serves one session over `input_fd` / `output_fd` (duplicated; the caller
/// keeps its own) on the calling thread, until input EOF with nothing in
/// flight, LSP `exit`, or a framing error. Returns the process exit code:
/// the protocol's (LSP: 0 only after `shutdown`), or 1 after a framing error.
int run_session(rpc::Protocol protocol, int input_fd, int output_fd, core::Logger& log,
                const core::Clock& clock, const ToolsFactory& tools,
                const BackendFactory& backend = {});
#endif

/// `ulsp serve --<protocol> --no-daemon`: `run_session` over stdin/stdout,
/// also ending on SIGTERM / SIGINT / SIGHUP and on parent death.
int run_stdio(rpc::Protocol protocol, const ToolsFactory& tools,
              const BackendFactory& backend = {});

/// The whole `ulsp` binary behind `main`: parse, then run. `args` excludes argv[0].
int run_cli(std::span<const std::string_view> args, const ToolsFactory& tools,
            const BackendFactory& backend = {});

} // namespace ulsp::runner

#endif // ULSP_ENGINE_RUNNER_RUNNER_HPP
