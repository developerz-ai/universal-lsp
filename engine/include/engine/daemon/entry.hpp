// The `ulsp` binary behind `main` (cli/main.cpp only forwards argv here):
//
//   ulsp serve --lsp|--mcp              the shim: through the shared daemon
//   ulsp serve --lsp|--mcp --no-daemon  runner mode: the engine in-process
//   ulsp daemon run                     the daemon itself (what the shim spawns)
//   ulsp daemon status|stop             ask the running daemon
//   ulsp <verb> ...                     the batch verbs (engine/cli/cli.hpp)
//
// Both serving modes host workspaces in a WorkspaceRegistry (ADR 0015) tuned by
// the environment: ULSP_MEMORY_BUDGET (size), ULSP_WORKSPACE_GRACE_MS and
// ULSP_DAEMON_IDLE_EXIT_MS (milliseconds). A malformed value is a usage error.
#ifndef ULSP_ENGINE_DAEMON_ENTRY_HPP
#define ULSP_ENGINE_DAEMON_ENTRY_HPP

#include <chrono>
#include <optional>
#include <span>
#include <string_view>

namespace ulsp::daemon {

/// `args` excludes argv[0]; returns the process exit code.
int run_main(std::span<const std::string_view> args);

/// A duration in whole milliseconds from an environment value; `fallback`
/// when unset. Garbage, zero or a sign is a ConfigError naming `name`.
std::chrono::milliseconds duration_from_env(const char* name, const char* value,
                                            std::chrono::milliseconds fallback);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_DAEMON_ENTRY_HPP
