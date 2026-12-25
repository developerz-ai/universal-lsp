#include "daemon/shim.hpp"

#include "daemon/socket.hpp"
#include "daemon/spawn.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/error.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/version.h"

#include <array>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <string>
#include <string_view>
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
/// On a restart the old daemon's socket can outlive the process that served
/// this session. Retry a freshly accepted stream that dies before its reply.
constexpr auto reconnect_wait = 2s;

/// The daemon's stream, spawning the daemon first when nothing listens.
OwnedHandle connect_or_spawn(const DaemonPaths& paths) {
    if (auto stream = connect_local(paths.socket)) {
        return std::move(*stream);
    }
    const core::FileLock spawning = core::FileLock::lock(paths.spawn_lock);
    if (auto stream = connect_local(paths.socket)) {
        return std::move(*stream); // another shim spawned it while we waited for the lock
    }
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

/// The client's handshake, remembered byte for byte so the new daemon sees the
/// same request the old one did. The shim forwards raw bytes, so it captures
/// whole frames here: content-length for LSP, one line for MCP.
class Handshake {
public:
    explicit Handshake(rpc::Protocol protocol) : lsp_(protocol == rpc::Protocol::lsp) {}

    /// Every chunk the client writes goes through here before the daemon gets it.
    void observe(std::string_view bytes) {
        if (complete()) {
            return;
        }
        pending_ += bytes;
        for (;;) {
            const auto frame = next_frame();
            if (!frame) {
                break;
            }
            if (need_initialize_ && is_method(*frame, "initialize")) {
                initialize_ = *frame;
                need_initialize_ = false;
            } else if (need_initialized_ && is_method(*frame, "notifications/initialized")) {
                initialized_ = *frame;
                need_initialized_ = false;
            }
            pending_.erase(0, consumed_);
        }
    }

    /// True once the client's `initialize` and `initialized` were both seen.
    bool complete() const noexcept { return !need_initialize_ && !need_initialized_; }

    /// The bytes to send to a new daemon before anything else from the client.
    /// A call that was already written to the dead daemon stays there: only the
    /// handshake is replayed, so a call is never sent twice.
    std::string replay() const {
        pending_.clear();
        return initialize_ + initialized_;
    }

    /// The first reply to a replayed `initialize` carries the id the client
    /// already got an answer for. It must not reach the client a second time.
    /// Both protocols answer with one framed message, possibly split over reads.
    std::string_view filter(std::string_view bytes) {
        if (!drop_reply_) {
            return bytes;
        }
        output_ += bytes;
        const auto frame = next_reply_frame();
        if (!frame) {
            return {};
        }
        drop_reply_ = false;
        out_pending_ = output_.substr(frame_size_);
        output_.clear();
        return out_pending_;
    }

    /// Called after the replay's bytes have been written to the new daemon.
    void armed() noexcept { drop_reply_ = true; }

private:
    /// A whole framed message including its header, or nullopt until more bytes
    /// arrive. Nothing here outlives `pending_`.
    std::optional<std::string_view> next_frame() const {
        if (!lsp_) {
            const auto newline = pending_.find('\n');
            if (newline == std::string::npos) {
                return std::nullopt;
            }
            consumed_ = newline + 1;
            return std::string_view(pending_).substr(0, consumed_);
        }
        const auto blank = pending_.find("\r\n\r\n");
        if (blank == std::string::npos) {
            return std::nullopt;
        }
        const auto colon = pending_.find("Content-Length:");
        if (colon == std::string::npos || colon > blank) {
            return std::nullopt;
        }
        const auto digits = colon + std::string_view("Content-Length:").size();
        const auto end = pending_.find("\r\n", digits);
        if (end == std::string::npos || end > blank) {
            return std::nullopt;
        }
        const auto length = std::stoull(pending_.substr(digits, end - digits));
        consumed_ = blank + 4 + length;
        if (pending_.size() < consumed_) {
            consumed_ = 0;
            return std::nullopt;
        }
        return std::string_view(pending_).substr(0, consumed_);
    }

    /// The first complete frame on the daemon's stream. Only that reply is
    /// dropped; every later byte, including partial ones, is kept.
    std::optional<std::string_view> next_reply_frame() const {
        if (!lsp_) {
            const auto newline = output_.find('\n');
            if (newline == std::string::npos) {
                return std::nullopt;
            }
            frame_size_ = newline + 1;
            return std::string_view(output_).substr(0, frame_size_);
        }
        const auto blank = output_.find("\r\n\r\n");
        if (blank == std::string::npos) {
            return std::nullopt;
        }
        const auto colon = output_.find("Content-Length:");
        if (colon == std::string::npos || colon > blank) {
            return std::nullopt;
        }
        const auto digits = colon + std::string_view("Content-Length:").size();
        const auto end = output_.find("\r\n", digits);
        if (end == std::string::npos || end > blank) {
            return std::nullopt;
        }
        frame_size_ = blank + 4 + std::stoull(output_.substr(digits, end - digits));
        if (output_.size() < frame_size_) {
            frame_size_ = 0;
            return std::nullopt;
        }
        return std::string_view(output_).substr(0, frame_size_);
    }

    static bool is_method(std::string_view frame, std::string_view name) {
        const auto at = frame.find("\"method\"");
        if (at == std::string_view::npos) {
            return false;
        }
        auto rest = frame.substr(at + 8);
        const auto colon = rest.find(':');
        if (colon == std::string_view::npos) {
            return false;
        }
        rest = rest.substr(colon + 1);
        const auto quote = rest.find('"');
        if (quote == std::string_view::npos) {
            return false;
        }
        rest = rest.substr(quote + 1);
        const auto end = rest.find('"');
        return end != std::string_view::npos && rest.substr(0, end) == name;
    }

    bool lsp_;
    mutable std::size_t consumed_ = 0;
    mutable std::size_t frame_size_ = 0;
    mutable std::string pending_;
    std::string initialize_;
    std::string initialized_;
    bool need_initialize_ = true;
    bool need_initialized_ = true;

    std::string output_;
    std::string out_pending_;
    bool drop_reply_ = false;
};

} // namespace

int run_shim(rpc::Protocol protocol, const fs::path& cwd, const std::function<void()>& opened) {
#if !defined(_WIN32)
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        throw core::IoError("daemon shim", "cannot ignore SIGPIPE", "report the platform");
    }
#endif
    const DaemonPaths paths = daemon_paths_from_environment();
    cache::ensure_private_dir(paths.dir);
    const ClientKind kind = protocol == rpc::Protocol::lsp ? ClientKind::lsp : ClientKind::mcp;
    auto stream = open_session(paths, kind, cwd);
    opened();

    Handshake handshake(protocol);
    int retries = 0;
    const auto reconnect = [&]() -> OwnedHandle {
        if (retries++ != 0) {
            return {};
        }
        if (!handshake.complete()) {
            return {}; // no replayable handshake: a fresh daemon would reject calls
        }
        OwnedHandle fresh;
        const auto until = std::chrono::steady_clock::now() + reconnect_wait;
        while (fresh.get() == no_handle && std::chrono::steady_clock::now() < until) {
            try {
                fresh = open_session(paths, kind, cwd);
            } catch (const core::IoError&) {
                std::this_thread::sleep_for(connect_retry);
            }
        }
        if (fresh.get() == no_handle) {
            return {};
        }
        const std::string replay = handshake.replay();
        if (!write_all(fresh.get(), replay)) {
            return {};
        }
        handshake.armed();
        retries = 0; // each distinct daemon drop gets its own reconnect
        return fresh;
    };
    const auto result = forward_stdio(
        stream.get(), reconnect, [&](std::string_view bytes) { handshake.observe(bytes); },
        [&](std::string_view bytes) { return handshake.filter(bytes); });
    if (result.is_reconnect()) {
        throw core::IoError("daemon shim", "the daemon left in the middle of the session",
                            "restart the client: it starts another daemon; `ulsp report` "
                            "says why this one went");
    }
    return result.exit_code;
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
