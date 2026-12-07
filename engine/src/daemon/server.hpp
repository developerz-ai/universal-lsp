// Private to the daemon: the per-user server process (ADR 0013). One I/O
// thread runs every connection's transport; one interactive pool runs every
// connection's handlers; the registry hosts every workspace any of them names.
//
// Lifecycle:
//   start   holds the instance lock, so a second daemon exits at once
//   drain   SIGTERM, `ulsp daemon stop`, idle exit: stop listening, answer
//           what is in flight, close every session, checkpoint, exit 0
//   handoff a client of another version: stop listening and release the
//           instance lock at once (the successor starts beside us), keep
//           serving our own sessions until they end, then exit
//   idle    no session and every workspace evicted for `idle_exit`: drain
#ifndef ULSP_ENGINE_SRC_DAEMON_SERVER_HPP
#define ULSP_ENGINE_SRC_DAEMON_SERVER_HPP

#include "daemon/socket.hpp"
#include "engine/core/log.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/session/workspace_registry.hpp"

#include <chrono>
#include <memory>

namespace ulsp::daemon {

struct DaemonConfig {
    DaemonPaths paths;
    session::RegistryOptions registry;
    std::chrono::milliseconds idle_exit{std::chrono::minutes{30}};
    /// How often eviction and the idle clock are looked at.
    std::chrono::milliseconds maintenance{std::chrono::seconds{1}};
};

/// Serves until drained; returns the process exit code. `instance` is the
/// held instance lock. Throws IoError when the socket cannot be bound.
int serve_daemon(DaemonConfig config, FileLock instance, core::Logger& log,
                 const core::Clock& clock);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SERVER_HPP
