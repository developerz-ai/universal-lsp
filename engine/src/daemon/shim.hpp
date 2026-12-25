// Private to the daemon: the client side. `ulsp serve --lsp|--mcp` without
// --no-daemon is the shim editors and agent harnesses spawn: it connects to
// the per-user daemon (spawning it under the spawn lock when absent, so 16
// shims started at once start one daemon), says hello, and forwards bytes
// both ways. A daemon of another version hands off and the shim spawns its own.
#ifndef ULSP_ENGINE_SRC_DAEMON_SHIM_HPP
#define ULSP_ENGINE_SRC_DAEMON_SHIM_HPP

#include "engine/daemon/protocol.hpp"
#include "engine/rpc/session.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::daemon {

/// Serves stdin/stdout through the daemon until it ends the session; the exit code.
/// `opened`: called once, when the daemon has taken the session.
int run_shim(rpc::Protocol protocol, const std::filesystem::path& cwd,
             const std::function<void()>& opened);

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
