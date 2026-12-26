// Private to the daemon: the client side. `ulsp serve --lsp|--mcp` without
// --no-daemon is the shim editors and agent harnesses spawn: it connects to
// the per-user daemon (spawning it under the spawn lock when absent, so 16
// shims started at once start one daemon), says hello, and forwards what each
// side says (pump.hpp). A daemon of another version hands off and the shim spawns
// its own. When the daemon goes, an MCP session does not: the next one takes it.
#ifndef ULSP_ENGINE_SRC_DAEMON_SHIM_HPP
#define ULSP_ENGINE_SRC_DAEMON_SHIM_HPP

#include "daemon/socket.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/rpc/session.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::daemon {

/// Serves stdin/stdout through the daemon until the session is over; the exit code.
/// `opened`: called once, when the daemon has taken the session.
int run_shim(rpc::Protocol protocol, const std::filesystem::path& cwd,
             const std::function<void()>& opened);

/// A stream to a daemon that goes on with an MCP session begun at another, of whatever
/// version it is; one is spawned when nothing listens. When none takes it within `patience`,
/// what the last look failed with, or an IoError. One that refuses it is not asked again.
OwnedHandle resume_session(const DaemonPaths& paths, const std::filesystem::path& cwd,
                           std::chrono::milliseconds patience);

struct ControlReply {
    std::string text;
    /// The daemon's own: a control question is answered whatever the client's is.
    std::string version;
};

/// Asks the running daemon `command` (server.cpp, `control`) without starting one.
/// An IoError when it does not answer, or lets a wait go past `patience`
/// (`limit_waits`); nullopt when none runs.
std::optional<ControlReply> ask_control(std::string_view command,
                                        std::optional<std::chrono::milliseconds> patience = {});

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SHIM_HPP
