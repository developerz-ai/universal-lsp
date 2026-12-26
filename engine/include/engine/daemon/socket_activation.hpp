// A service manager starting the daemon (docs/engine/daemon.md, "Running as a
// service"), spoken natively — no libsystemd, no liblaunch wrapper library:
//
//   systemd  socket activation: $LISTEN_PID/$LISTEN_FDS hand over fd 3, the
//            listening socket of ulsp.socket; readiness and shutdown are one
//            datagram each to $NOTIFY_SOCKET (`READY=1`, `STOPPING=1`).
//   launchd  launch_activate_socket("Listeners") (macOS only; untested in CI).
//
// The socket a manager hands over must be the one the shim connects to
// (protocol.hpp): a unit listening elsewhere is a ConfigError at start, not a
// daemon nobody can reach.
#ifndef ULSP_ENGINE_DAEMON_SOCKET_ACTIVATION_HPP
#define ULSP_ENGINE_DAEMON_SOCKET_ACTIVATION_HPP

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::daemon {

/// A daemon that a manager started makes no way for another version's client before this is
/// over: the manager starts the same binary again, at once, and systemd gives a unit up, with
/// its socket, that starts more than five times in ten seconds. It covers no failure: those
/// the unit paces itself (RestartSec).
inline constexpr std::chrono::seconds activated_rest{3};

/// The first inherited descriptor under systemd's protocol.
inline constexpr int listen_fds_start = 3;

/// Pure: the inherited descriptor when `listen_pid` names `self_pid` and
/// `listen_fds` is "1"; nullopt when either is unset or the fds are another
/// process's. Any other count, or garbage, is a ConfigError — the daemon
/// serves exactly one socket.
std::optional<int> parse_listen_fds(const char* listen_pid, const char* listen_fds,
                                    std::int64_t self_pid);

/// The listening socket a service manager handed this process, checked to be
/// a listening local stream socket bound at `expected`; nullopt when started
/// by hand or by the shim. Clears $LISTEN_* so nothing this process starts
/// inherits them. Throws ConfigError on a mismatch.
std::optional<int> activated_socket(const std::filesystem::path& expected);

/// Pure: the `sockaddr_un` path bytes for a $NOTIFY_SOCKET value — an
/// absolute path, or `@name` for the abstract namespace (leading NUL);
/// nullopt when unset or empty. A relative or overlong value is a ConfigError.
std::optional<std::string> notify_address(const char* notify_socket);

/// Sends `state` (e.g. "READY=1") to $NOTIFY_SOCKET; a no-op returning true
/// when unset. False when the datagram could not be sent: the manager is
/// told nothing, and the caller logs it.
bool notify_service(std::string_view state);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_DAEMON_SOCKET_ACTIVATION_HPP
