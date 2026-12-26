#include "daemon/shim.hpp"

#include "daemon/pump.hpp"
#include "daemon/relay.hpp"
#include "daemon/socket.hpp"
#include "daemon/spawn.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/daemon/socket_activation.hpp"
#include "engine/version.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <exception>
#include <system_error>
#include <thread>
#include <utility>

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr auto spawn_wait = 10s;
constexpr auto connect_retry = 10ms;
constexpr auto longest_retry = 1s;
constexpr int max_attempts = 5;
/// For the next daemon. Over the 30 s the last one takes at most to leave a service manager's
/// socket (DaemonConfig::handoff_patience), with the start of the next.
constexpr auto resume_patience = 40s;

using Time = std::chrono::steady_clock::time_point;

Time now() {
    return std::chrono::steady_clock::now();
}

/// Where the daemon this process spawns keeps its indexes and its log.
fs::path cache_base() {
    return cache::cache_base(cache::cache_env_from_environment());
}

/// The daemon's stream, spawning the daemon first when nothing listens. Nullopt when none
/// listens by `until`, or `spawn_wait` after it was spawned.
std::optional<OwnedHandle> connect_or_spawn(const DaemonPaths& paths, Time until) {
    for (;;) {
        if (auto stream = connect_local(paths.socket)) {
            return stream;
        }
        if (const auto spawning = core::FileLock::try_lock(paths.spawn_lock)) {
            if (auto stream = connect_local(paths.socket)) {
                return stream; // another shim spawned it since we looked
            }
            cache::require_writable(cache_base()); // the daemon would fail on it where nobody sees
            spawn_detached(self_executable(), run_daemon_errand);
            until = std::min(until, now() + spawn_wait);
            while (now() < until) {
                if (auto stream = connect_local(paths.socket)) {
                    return stream;
                }
                std::this_thread::sleep_for(connect_retry); // the daemon is binding its stream
            }
            return std::nullopt;
        }
        if (now() >= until) {
            return std::nullopt;
        }
        std::this_thread::sleep_for(connect_retry); // another shim is at it
    }
}

/// A connected, handshaken daemon stream of the current version.
OwnedHandle open_session(const DaemonPaths& paths, ClientKind kind, const fs::path& cwd) {
    int refused = 0;
    std::string other; // the version that does answer
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        auto stream = connect_or_spawn(paths, Time::max());
        if (!stream) {
            throw core::IoError("daemon shim",
                                "the daemon did not listen at " + paths.socket.string() +
                                    " within " + std::to_string(spawn_wait.count()) + "s",
                                "its log says why: " + (cache_base() / "daemon.log").string() +
                                    "; or run with --no-daemon");
        }
        if (!write_all(stream->get(), encode(Hello{std::string(version_string()), kind, cwd}))) {
            continue; // it died between accept and hello: respawn
        }
        const auto line = read_line(stream->get(), max_handshake_line);
        if (!line) {
            continue;
        }
        const Reply reply = parse_reply(*line).value();
        if (reply.ok) {
            return std::move(*stream);
        }
        other = reply.version;
        // A daemon of another version stopped listening and drains; ours spawns next. Refused
        // twice, there is a service manager that started the other: it may make way after this.
        if (++refused == 2) {
            std::this_thread::sleep_for(activated_rest);
        }
    }
    throw core::IoError("daemon shim",
                        "no daemon of version " + std::string(version_string()) + " after " +
                            std::to_string(max_attempts) + " attempts" +
                            (other.empty() ? "" : ": one of version " + other + " answers"),
                        other.empty()
                            ? "run `ulsp daemon stop`, then retry; or run with --no-daemon"
                            : "bring both installations to one version (`ulsp update`); or "
                              "run with --no-daemon");
}

} // namespace

int run_shim(rpc::Protocol protocol, const fs::path& cwd, const std::function<void()>& opened) {
#if !defined(_WIN32)
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        throw core::IoError("daemon shim", "cannot ignore SIGPIPE", "report the platform");
    }
#endif
    const DaemonPaths paths = daemon_paths_from_environment();
    cache::ensure_private_dir(paths.dir);
    OwnedHandle stream = open_session(
        paths, protocol == rpc::Protocol::lsp ? ClientKind::lsp : ClientKind::mcp, cwd);
    opened();
    Relay relay(protocol);
    ClientEnds client;
    const auto code = carry(relay, client, std::move(stream),
                            [&] { return resume_session(paths, cwd, resume_patience); });
    if (!code) {
        throw core::IoError("daemon shim", "the daemon left in the middle of the session",
                            "restart the client: it starts another daemon; `ulsp report` "
                            "says why this one went");
    }
    return *code;
}

OwnedHandle resume_session(const DaemonPaths& paths, const fs::path& cwd,
                           std::chrono::milliseconds patience) {
    const Time until = now() + patience;
    const std::string hello =
        encode(Hello{std::string(version_string()), ClientKind::mcp, cwd, true});
    std::chrono::milliseconds pause = connect_retry;
    std::exception_ptr failed; // the last look, when it did
    for (;;) {
        std::optional<OwnedHandle> stream;
        failed = nullptr;
        try {
            stream = connect_or_spawn(paths, until);
        } catch (const core::Error&) {
            // No process to be had, or a disk that is full: that may pass while there is time.
            failed = std::current_exception();
        }
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(until - now());
        if (left.count() <= 0) {
            break;
        }
        if (stream) {
            limit_waits(stream->get(), left); // a service manager listens before its daemon runs
            const auto line = write_all(stream->get(), hello)
                                  ? read_line(stream->get(), max_handshake_line)
                                  : std::nullopt;
            if (line) {
                const Reply reply = parse_reply(*line).value();
                if (!reply.ok) {
                    throw core::IoError("daemon shim",
                                        "the daemon (" + reply.version +
                                            ") takes no session of ulsp " + version_string(),
                                        "restart the client: it begins a new session");
                }
                limit_waits(stream->get(), std::nullopt);
                return std::move(*stream);
            }
        }
        // It died, or is about to leave, or is of a version (1.2 and before) that hangs up on
        // `resume`: another may come.
        std::this_thread::sleep_for(pause);
        pause = std::min<std::chrono::milliseconds>(2 * pause, longest_retry);
    }
    if (failed) {
        std::rethrow_exception(failed);
    }
    throw core::IoError("daemon shim",
                        "the daemon is gone, and no other took the session within " +
                            std::to_string(patience.count()) + " ms",
                        "restart the client: it begins a new session; `ulsp report` says why "
                        "the daemon went");
}

std::optional<ControlReply> ask_control(std::string_view command,
                                        std::optional<std::chrono::milliseconds> patience) {
    const auto lost = [](const std::string& problem) {
        return core::IoError("daemon control", problem,
                             "try again; if it stays so, `ulsp daemon stop` or kill it");
    };
    const DaemonPaths paths = daemon_paths_from_environment();
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(paths.dir, ec))) {
        return std::nullopt;
    }
    // As run_shim(): in a shared /tmp, whoever made this directory is who would answer.
    cache::ensure_private_dir(paths.dir);
    const auto stream = connect_local(paths.socket);
    if (!stream) {
        return std::nullopt;
    }
    limit_waits(stream->get(), patience);
    const fs::path cwd = fs::current_path(ec);
    if (!write_all(stream->get(), encode(Hello{std::string(version_string()), ClientKind::control,
                                               ec ? fs::path("/") : cwd}) +
                                      std::string(command) + "\n")) {
        return std::nullopt; // it went away: a dying process holds its socket a moment longer
    }
    const auto line = read_line(stream->get(), max_handshake_line);
    if (!line && !patience) {
        return std::nullopt; // closed unanswered, as above: with no limit, no read gives up
    }
    const auto reply =
        line ? parse_reply(*line) : core::Result<Reply>(core::fail(lost("no handshake reply")));
    if (!reply) {
        throw lost("no handshake reply");
    }
    ControlReply out{{}, reply.value().version};
    std::array<char, 4096> buffer{};
    while (const auto got = read_some(stream->get(), buffer)) {
        out.text.append(buffer.data(), got);
    }
    return out;
}

} // namespace ulsp::daemon
