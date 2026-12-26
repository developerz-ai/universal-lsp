// Private to the daemon: the per-user server process (ADR 0013). One I/O
// thread runs every connection's transport; one interactive pool runs every
// connection's handlers — created with the first session, joined with the
// last (sessions.hpp); the registry hosts every workspace any of them names.
//
// Lifecycle:
//   start   holds the instance lock, so a second daemon exits at once
//   drain   SIGTERM, `ulsp daemon stop`, idle exit: stop listening, answer
//           what is in flight, close every session, checkpoint, exit 0. Two
//           waits, each `drain_patience` long at most, and each cut short by
//           another SIGTERM: for the answers, after which the sessions are
//           closed without them, and for the workspaces, after which the
//           process leaves with whatever does not end still in it
//   handoff a client of another version: stop listening and release the
//           instance lock at once (the successor starts beside us), keep
//           serving our own sessions until they end, then exit. On the socket
//           of a service manager, which starts no successor beside us, the
//           MCP sessions are left to it at once and the others for as long
//           as `handoff_patience`
//   idle    no session and every workspace evicted for `idle_exit`: drain.
//           At rest the process is the I/O thread blocked in the kernel: no
//           pool, no host thread, no timer but the one idle-exit deadline,
//           heap handed back (docs/engine/daemon.md, "Resource footprint").
#ifndef ULSP_ENGINE_SRC_DAEMON_SERVER_HPP
#define ULSP_ENGINE_SRC_DAEMON_SERVER_HPP

#include "daemon/socket.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/core/log.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/session/serve_settings.hpp"
#include "engine/session/workspace_registry.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

namespace ulsp::daemon {

struct DaemonConfig {
    DaemonPaths paths;
    session::RegistryOptions registry;
    /// After the last workspace is evicted with no session left; 0: never.
    std::chrono::milliseconds idle_exit = session::default_idle_exit;
    /// How often eviction is looked at — only while anything is connected
    /// or loaded; an idle daemon has no periodic timer.
    std::chrono::milliseconds maintenance{std::chrono::seconds{1}};
    /// How long a drain waits for what is in flight, and then for the workspaces to
    /// checkpoint. Over the 8 s a tool call may take (mcp::default_deadline); twice this
    /// is under what a service manager waits before it kills: 20 s in launchd, 30 s in
    /// packaging/systemd/ulsp.service.
    std::chrono::milliseconds drain_patience{std::chrono::seconds{9}};
    /// How long an editor's session keeps a client of another version waiting, where a service
    /// manager holds the socket. With the two waits above it makes the 30 s after which
    /// systemd kills, and which launchd does not count: this way nothing is cut off.
    std::chrono::milliseconds handoff_patience{std::chrono::seconds{12}};
    /// Ends the process past a thread that does not end, on a disk that does not answer:
    /// joining it would wait as long. Test seam: one that returns has the drain wait on.
    std::function<void()> leave_now = [] { std::_Exit(0); };
    /// `<cache home>/ulsp` and its TTL (ULSP_CACHE_TTL; 0: no automatic sweep).
    std::filesystem::path cache_base;
    std::chrono::seconds cache_ttl{0};
    /// The listening socket a service manager handed over (socket_activation.hpp).
    std::optional<int> inherited_socket;
};

/// Serves until drained; returns the process exit code. `instance` is the held
/// instance lock; nullopt only on an inherited socket, which is one daemon's as it is.
/// Throws IoError when the socket cannot be bound.
int serve_daemon(DaemonConfig config, std::optional<core::FileLock> instance, core::Logger& log,
                 const core::Clock& clock);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SERVER_HPP
