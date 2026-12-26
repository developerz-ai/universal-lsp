// Private to the daemon: the shim's reading and writing, one path on every platform. Three
// threads over one Relay, which says what goes where:
//
//   the caller's   daemon -> client, and to the next daemon when this one goes
//   reader         client -> relay
//   writer         relay -> daemon
//
// Two directions and no thread that does both: a daemon that takes no more requests until
// its answers are read would otherwise wait for a shim that waits for it. All three block in
// the kernel: a session nobody uses costs no wake-up.
#ifndef ULSP_ENGINE_SRC_DAEMON_PUMP_HPP
#define ULSP_ENGINE_SRC_DAEMON_PUMP_HPP

#include "daemon/relay.hpp"
#include "daemon/socket.hpp"

#include <functional>
#include <optional>

namespace ulsp::daemon {

/// A stream to a daemon that has taken the session. Throws a core::Error when none does.
using Reconnect = std::function<OwnedHandle()>;

/// Carries `relay`'s session between `client` and the daemon at `stream` until it is over;
/// `reconnect` is called each time the daemon is gone and the client wants something of it.
///
/// The exit code: the one the daemon ended the session with, 0 when the client left and
/// nobody owed it an answer, 1 when it reads no more. Nullopt: the daemon is gone and the
/// session cannot outlive it (Relay::outlives_daemon). What `reconnect` throws is thrown
/// on, once everything the client waits for is answered with it.
std::optional<int> carry(Relay& relay, ClientEnds& client, OwnedHandle stream,
                         const Reconnect& reconnect);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_PUMP_HPP
