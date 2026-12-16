// The `ulsp` binary behind `main` (cli/main.cpp only forwards argv here):
//
//   ulsp serve --lsp|--mcp              the shim: through the shared daemon
//   ulsp serve --lsp|--mcp --no-daemon  runner mode: the engine in-process
//   ulsp daemon run                     the daemon itself (what the shim spawns,
//                                       or systemd/launchd start on a connect)
//   ulsp daemon status|stats|stop       ask the running daemon
//   ulsp service install|uninstall|status   the user units (service.hpp)
//   ulsp <verb> ...                     the batch verbs (engine/cli/cli.hpp)
//
// Both serving modes host workspaces in a WorkspaceRegistry (ADR 0015) tuned by
// the environment: ULSP_MEMORY_BUDGET (size), ULSP_WORKSPACE_GRACE_MS and
// ULSP_WORKSPACE_IDLE_MS (milliseconds, above 0), ULSP_DAEMON_IDLE_EXIT_MS
// (milliseconds; 0 = never); the daemon sweeps unused caches by ULSP_CACHE_TTL
// (engine/cache/sweep.hpp). A malformed value is a usage error.
#ifndef ULSP_ENGINE_DAEMON_ENTRY_HPP
#define ULSP_ENGINE_DAEMON_ENTRY_HPP

#include <chrono>
#include <optional>
#include <span>
#include <string_view>

namespace ulsp::daemon {

/// How long a daemon at rest (no session, every workspace evicted) waits
/// before it exits.
inline constexpr std::chrono::milliseconds default_idle_exit = std::chrono::minutes{30};

/// From here on a crash of this process leaves a file in the user's state
/// directory (engine/crash/crash.hpp).
void record_crashes() noexcept;

/// `args` excludes argv[0]; returns the process exit code.
int run_main(std::span<const std::string_view> args);

/// A duration in whole milliseconds from an environment value; `fallback`
/// when unset. Garbage, zero or a sign is a ConfigError naming `name`.
std::chrono::milliseconds duration_from_env(const char* name, const char* value,
                                            std::chrono::milliseconds fallback);

/// ULSP_DAEMON_IDLE_EXIT_MS: `default_idle_exit` when unset, "0" is 0 (never
/// exit), anything else as `duration_from_env`.
std::chrono::milliseconds idle_exit_from_env(const char* value);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_DAEMON_ENTRY_HPP
