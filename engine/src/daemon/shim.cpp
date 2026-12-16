#include "daemon/shim.hpp"

#include "daemon/socket.hpp"
#include "daemon/spawn.hpp"
#include "engine/cache/location.hpp"
#include "engine/version.h"

#include <array>
#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>
#include <utility>

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr auto spawn_wait = 10s;
constexpr auto connect_retry = 10ms;
constexpr int max_attempts = 5;

/// The daemon's stream, spawning the daemon first when nothing listens.
OwnedHandle connect_or_spawn(const DaemonPaths& paths) {
    if (auto stream = connect_local(paths.socket)) {
        return std::move(*stream);
    }
    const FileLock spawning = FileLock::lock(paths.spawn_lock);
    if (auto stream = connect_local(paths.socket)) {
        return std::move(*stream); // another shim spawned it while we waited for the lock
    }
    spawn_daemon(self_executable());
    const auto until = std::chrono::steady_clock::now() + spawn_wait;
    while (std::chrono::steady_clock::now() < until) {
        if (auto stream = connect_local(paths.socket)) {
            return std::move(*stream);
        }
        std::this_thread::sleep_for(connect_retry); // the daemon is binding its stream
    }
    throw core::IoError("daemon shim",
                        "the daemon did not listen at " + paths.socket.string() + " within " +
                            std::to_string(spawn_wait.count()) + "s",
                        "see the daemon log in the cache directory; or run with --no-daemon");
}

/// A connected, handshaken daemon stream of the current version.
OwnedHandle open_session(const DaemonPaths& paths, ClientKind kind, const fs::path& cwd) {
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        auto stream = connect_or_spawn(paths);
        if (!write_all(stream.get(), encode(Hello{std::string(version_string()), kind, cwd}))) {
            continue; // it died between accept and hello: respawn
        }
        const auto line = read_line(stream.get(), max_handshake_line);
        if (!line) {
            continue;
        }
        const Reply reply = parse_reply(*line).value();
        if (reply.ok) {
            return stream;
        }
        // A daemon of another version stopped listening and drains; ours spawns next.
    }
    throw core::IoError("daemon shim",
                        "no daemon of version " + std::string(version_string()) + " after " +
                            std::to_string(max_attempts) + " attempts",
                        "run `ulsp daemon stop`, then retry; or run with --no-daemon");
}

} // namespace

int run_shim(rpc::Protocol protocol, const fs::path& cwd) {
#if !defined(_WIN32)
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        throw core::IoError("daemon shim", "cannot ignore SIGPIPE", "report the platform");
    }
#endif
    const DaemonPaths paths = daemon_paths_from_environment();
    cache::ensure_private_dir(paths.dir);
    const auto stream = open_session(
        paths, protocol == rpc::Protocol::lsp ? ClientKind::lsp : ClientKind::mcp, cwd);
    return forward_stdio(stream.get());
}

int run_control(std::string_view command, std::ostream& out,
                std::optional<std::chrono::milliseconds> patience) {
    const DaemonPaths paths = daemon_paths_from_environment();
    const auto stream = connect_local(paths.socket);
    if (!stream) {
        out << "daemon: not running (" << paths.socket.string() << ")\n";
        return 1;
    }
    if (patience) {
        limit_waits(stream->get(), *patience);
    }
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (!write_all(stream->get(), encode(Hello{std::string(version_string()), ClientKind::control,
                                               ec ? fs::path("/") : cwd}) +
                                      std::string(command) + "\n")) {
        out << "daemon: the connection failed\n";
        return 1;
    }
    const auto reply = read_line(stream->get(), max_handshake_line);
    if (!reply || !parse_reply(*reply)) {
        out << "daemon: no handshake reply\n";
        return 1;
    }
    std::array<char, 4096> buffer{};
    while (const auto got = read_some(stream->get(), buffer)) {
        out.write(buffer.data(), static_cast<std::streamsize>(got));
    }
    return 0;
}

} // namespace ulsp::daemon
