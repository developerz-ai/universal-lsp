// The `ulsp` process behind `main`: runs the command line (engine/cli/cli.hpp) with
// the commands that live in this library.
//
//   ulsp serve --lsp|--mcp              the shim: through the shared daemon
//   ulsp serve --lsp|--mcp --no-daemon  runner mode: the engine in-process
//   ulsp daemon run                     the daemon itself (what the shim spawns,
//                                       or systemd/launchd start on a connect)
//   ulsp daemon status|stats|stop       ask the running daemon
//   ulsp service install|uninstall|status   the user units (service.hpp)
//
// Both serving modes host workspaces in a WorkspaceRegistry (ADR 0015) tuned by the
// environment (session/serve_settings.hpp).
#ifndef ULSP_ENGINE_DAEMON_ENTRY_HPP
#define ULSP_ENGINE_DAEMON_ENTRY_HPP

#include "engine/cli/cli.hpp"
#include "engine/core/log.hpp"

#include <span>
#include <string_view>

namespace ulsp::daemon {

/// From here on a crash of this process leaves a file in the user's state
/// directory (engine/crash/crash.hpp).
void record_crashes() noexcept;

/// One line in the daemon's log from a process that is not it: an append, never a rotation.
void log_beside_daemon(core::LogLevel level, std::string_view message) noexcept;

/// `args` excludes argv[0]; returns the process exit code. `outside`: what the program
/// adds to this library's commands.
int run_main(std::span<const std::string_view> args, cli::Outside outside = {});

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_DAEMON_ENTRY_HPP
