#include "daemon/shim.hpp"

#include "daemon/socket.hpp"
#include "daemon/spawn.hpp"
#include "engine/cache/location.hpp"
#include "engine/version.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <iostream>
#include <memory>
#include <thread>
#include <utility>

#if !defined(_WIN32)
#include <poll.h>
#include <unistd.h>
#endif

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

// How long a spawned daemon may take to listen. Generous: on a box stalled by
// memory pressure or every core busy (a sanitizer CI runner, a big build) a
// start has been measured at 10-20 s, and giving up early fails the editor's
// server start for nothing. A daemon that never comes still fails, just later.
constexpr auto spawn_wait = 45s;
constexpr auto connect_retry = 10ms;
constexpr int max_attempts = 5;

class Fd {
public:
    explicit Fd(int fd) noexcept : fd_(fd) {}

    ~Fd() {
#if !defined(_WIN32)
        if (fd_ >= 0) {
            ::close(fd_);
        }
#endif
    }

    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&&) = delete;
    Fd& operator=(Fd&&) = delete;

    int get() const noexcept { return fd_; }

    int release() noexcept { return std::exchange(fd_, -1); }

private:
    int fd_;
};

/// The daemon's socket, spawning the daemon first when nothing listens.
int connect_or_spawn(const DaemonPaths& paths) {
    if (const auto fd = connect_local(paths.socket)) {
        return *fd;
    }
    const FileLock spawning = FileLock::lock(paths.spawn_lock);
    if (const auto fd = connect_local(paths.socket)) {
        return *fd; // another shim spawned it while we waited for the lock
    }
    spawn_daemon(self_executable());
    const auto until = std::chrono::steady_clock::now() + spawn_wait;
    while (std::chrono::steady_clock::now() < until) {
        if (const auto fd = connect_local(paths.socket)) {
            return *fd;
        }
        std::this_thread::sleep_for(connect_retry); // the daemon is binding its socket
    }
    throw core::IoError("daemon shim",
                        "the daemon did not listen at " + paths.socket.string() + " within " +
                            std::to_string(spawn_wait.count()) + "s",
                        "see the daemon log in the cache directory; or run with --no-daemon");
}

/// A connected, handshaken socket to a daemon of this version.
int open_session(const DaemonPaths& paths, ClientKind kind, const fs::path& cwd) {
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        auto fd = std::make_unique<Fd>(connect_or_spawn(paths));
        if (!write_all(fd->get(), encode(Hello{std::string(version_string()), kind, cwd}))) {
            continue; // it died between accept and hello: respawn
        }
        const auto line = read_line(fd->get(), max_handshake_line);
        if (!line) {
            continue;
        }
        const Reply reply = parse_reply(*line).value();
        if (reply.ok) {
            return fd->release();
        }
        // A daemon of another version: it stopped listening and drains; ours spawns next.
    }
    throw core::IoError("daemon shim",
                        "no daemon of version " + std::string(version_string()) + " after " +
                            std::to_string(max_attempts) + " attempts",
                        "run `ulsp daemon stop`, then retry; or run with --no-daemon");
}

/// stdin -> socket, socket -> stdout, until the daemon closes the session.
int forward(int sock) {
    std::array<char, std::size_t{64} * 1024> buffer{};
    bool input_open = true;
    for (;;) {
        std::array<pollfd, 2> fds{{{sock, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}}};
        const int ready = ::poll(fds.data(), input_open ? 2 : 1, -1);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            return 1;
        }
        if ((fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            const ssize_t got = ::read(sock, buffer.data(), buffer.size());
            if (got < 0 && errno == EINTR) {
                continue;
            }
            if (got <= 0) {
                return got == 0 ? 0 : 1; // the daemon ended the session
            }
            if (!write_all(STDOUT_FILENO,
                           std::string_view(buffer.data(), static_cast<std::size_t>(got)))) {
                return 1; // the client is gone
            }
        }
        if (input_open && (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            const ssize_t got = ::read(STDIN_FILENO, buffer.data(), buffer.size());
            if (got < 0 && errno == EINTR) {
                continue;
            }
            if (got <= 0) {
                input_open = false;
                close_write(sock); // EOF: the daemon answers what is in flight, then closes
                continue;
            }
            if (!write_all(sock, std::string_view(buffer.data(), static_cast<std::size_t>(got)))) {
                return 1;
            }
        }
    }
}

} // namespace

int run_shim(rpc::Protocol protocol, const fs::path& cwd) {
#if defined(_WIN32)
    (void)protocol;
    (void)cwd;
    throw core::ConfigError("daemon shim", "the shared daemon is not served on Windows yet",
                            "run with --no-daemon (runner mode)");
#else
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        throw core::IoError("daemon shim", "cannot ignore SIGPIPE", "report the platform");
    }
    const DaemonPaths paths = daemon_paths_from_environment();
    cache::ensure_private_dir(paths.dir);
    const Fd sock(open_session(
        paths, protocol == rpc::Protocol::lsp ? ClientKind::lsp : ClientKind::mcp, cwd));
    return forward(sock.get());
#endif
}

int run_control(std::string_view command, std::ostream& out) {
#if defined(_WIN32)
    out << "daemon: not running (no shared daemon on Windows yet)\n";
    (void)command;
    return 1;
#else
    const DaemonPaths paths = daemon_paths_from_environment();
    const auto fd = connect_local(paths.socket);
    if (!fd) {
        out << "daemon: not running (" << paths.socket.string() << ")\n";
        return 1;
    }
    const Fd sock(*fd);
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (!write_all(sock.get(), encode(Hello{std::string(version_string()), ClientKind::control,
                                            ec ? fs::path("/") : cwd}) +
                                   std::string(command) + "\n")) {
        out << "daemon: the connection failed\n";
        return 1;
    }
    const auto reply = read_line(sock.get(), max_handshake_line);
    if (!reply || !parse_reply(*reply)) {
        out << "daemon: no handshake reply\n";
        return 1;
    }
    std::array<char, 4096> buffer{};
    for (;;) {
        const ssize_t got = ::read(sock.get(), buffer.data(), buffer.size());
        if (got <= 0) {
            break;
        }
        out.write(buffer.data(), got);
    }
    return 0;
#endif
}

} // namespace ulsp::daemon
