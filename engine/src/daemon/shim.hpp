// Private to the daemon: the client side. `ulsp serve --lsp|--mcp` without
// --no-daemon is the shim editors and agent harnesses spawn: it connects to
// the per-user daemon (spawning it under the spawn lock when absent, so 16
// shims started at once start one daemon), says hello, and forwards bytes
// both ways. A daemon of another version hands off and the shim spawns its own.
#ifndef ULSP_ENGINE_SRC_DAEMON_SHIM_HPP
#define ULSP_ENGINE_SRC_DAEMON_SHIM_HPP

#include "engine/daemon/protocol.hpp"
#include "engine/rpc/session.hpp"

#include <filesystem>
#include <iosfwd>
#include <string_view>

namespace ulsp::daemon {

/// Serves stdin/stdout through the daemon until it ends the session; the exit code.
int run_shim(rpc::Protocol protocol, const std::filesystem::path& cwd);

/// `ulsp daemon status|stats|stop`: sends `command`, prints the answer. 1 when no
/// daemon runs, or it lets a wait go past `patience` (POSIX: `limit_waits`).
int run_control(std::string_view command, std::ostream& out,
                std::optional<std::chrono::milliseconds> patience = std::nullopt);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SHIM_HPP
