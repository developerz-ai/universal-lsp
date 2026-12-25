#include "daemon/shim.hpp"

#include "daemon/socket.hpp"
#include "daemon/spawn.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/version.h"

#include <array>
#include <chrono>
#include <csignal>
#include <system_error>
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
    const core::FileLock spawning = core::FileLock::lock(paths.spawn_lock);
    if (auto stream = connect_local(paths.socket)) {
        return std::move(*stream); // another shim spawned it while we waited for the lock
    }
    const fs::path cache = cache::cache_base(cache::cache_env_from_environment());
    cache::require_writable(cache); // the daemon would fail on it where nobody sees
    spawn_detached(self_executable(), run_daemon_errand);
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
                        "its log says why: " + (cache / "daemon.log").string() +
                            "; or run with --no-daemon");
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

int run_shim(rpc::Protocol protocol, const fs::path& cwd, const std::function<void()>& opened) {
#if !defined(_WIN32)
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        throw core::IoError("daemon shim", "cannot ignore SIGPIPE", "report the platform");
    }
#endif
    const DaemonPaths paths = daemon_paths_from_environment();
    cache::ensure_private_dir(paths.dir);
    const auto stream = open_session(
        paths, protocol == rpc::Protocol::lsp ? ClientKind::lsp : ClientKind::mcp, cwd);
    opened();
    const auto code = forward_stdio(stream.get());
    if (!code) {
        throw core::IoError("daemon shim", "the daemon left in the middle of the session",
                            "restart the client: it starts another daemon; `ulsp report` "
                            "says why this one went");
    }
    return *code;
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
    if (patience) {
        limit_waits(stream->get(), *patience);
    }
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
