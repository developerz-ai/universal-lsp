// Private to the daemon: the per-user server process (ADR 0013). One I/O
// thread runs every connection's transport; one interactive pool runs every
// connection's handlers — created with the first session, joined with the
// last; the registry hosts every workspace any of them names.
//
// Lifecycle:
//   start   holds the instance lock, so a second daemon exits at once
//   drain   SIGTERM, `ulsp daemon stop`, idle exit: stop listening, answer
//           what is in flight, close every session, checkpoint, exit 0
//   handoff a client of another version: stop listening and release the
//           instance lock at once (the successor starts beside us), keep
//           serving our own sessions until they end, then exit
//   idle    no session and every workspace evicted for `idle_exit`: drain.
//           At rest the process is the I/O thread blocked in the kernel: no
//           pool, no host thread, no timer but the one idle-exit deadline,
//           heap handed back (docs/engine/daemon.md, "Resource footprint").
#ifndef ULSP_ENGINE_SRC_DAEMON_SERVER_HPP
#define ULSP_ENGINE_SRC_DAEMON_SERVER_HPP

#include "daemon/socket.hpp"
#include "engine/core/log.hpp"
#include "engine/daemon/entry.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/session/workspace_registry.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>

namespace ulsp::daemon {

struct DaemonConfig {
    DaemonPaths paths;
    session::RegistryOptions registry;
    /// After the last workspace is evicted with no session left; 0: never.
    std::chrono::milliseconds idle_exit = default_idle_exit;
    /// How often eviction is looked at — only while anything is connected
    /// or loaded; an idle daemon has no periodic timer.
    std::chrono::milliseconds maintenance{std::chrono::seconds{1}};
    /// `<cache home>/ulsp` and its TTL (ULSP_CACHE_TTL; 0: no automatic sweep).
    std::filesystem::path cache_base;
    std::chrono::seconds cache_ttl{0};
    /// The listening socket a service manager handed over (socket_activation.hpp).
    std::optional<int> inherited_socket;
};

/// Serves until drained; returns the process exit code. `instance` is the
/// held instance lock. Throws IoError when the socket cannot be bound.
int serve_daemon(DaemonConfig config, FileLock instance, core::Logger& log,
                 const core::Clock& clock);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SERVER_HPP
