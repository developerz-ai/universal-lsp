// The service manager's part of socket activation, played by a test: the listening socket, the
// notify socket, and a daemon started on them the way systemd does it. Linux.
#ifndef ULSP_TESTS_ENGINE_DAEMON_ACTIVATION_HPP
#define ULSP_TESTS_ENGINE_DAEMON_ACTIVATION_HPP

#include "engine/daemon/socket_activation.hpp"
#include "repo_fixture.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {

/// A listening socket at `path`, as systemd's ulsp.socket would hold it.
inline int listen_at(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    std::filesystem::permissions(path.parent_path(), std::filesystem::perms::owner_all);
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    path.string().copy(static_cast<char*>(address.sun_path), sizeof(address.sun_path) - 1);
    EXPECT_EQ(::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    EXPECT_EQ(::listen(fd, 16), 0);
    return fd;
}

/// A datagram socket at `path`, as systemd's $NOTIFY_SOCKET.
inline int notify_at(const std::filesystem::path& path) {
    const int fd = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    path.string().copy(static_cast<char*>(address.sun_path), sizeof(address.sun_path) - 1);
    EXPECT_EQ(::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    return fd;
}

inline std::vector<std::string> notifications(int fd) {
    std::vector<std::string> out;
    std::array<char, 256> buffer{};
    for (ssize_t n = 0; (n = ::recv(fd, buffer.data(), buffer.size(), MSG_DONTWAIT)) > 0;) {
        out.emplace_back(buffer.data(), static_cast<std::size_t>(n));
    }
    return out;
}

/// `<exe> daemon run` the way systemd starts it: the socket on fd 3,
/// LISTEN_PID naming the child itself, LISTEN_FDS=1.
inline pid_t start_activated(std::string exe, int listener,
                             const std::map<std::string, std::string>& env) {
    std::vector<std::string> flat;
    for (const auto& [k, v] : env) {
        flat.push_back(k + "=" + v);
    }
    flat.emplace_back("LISTEN_FDS=1");
    std::string pid_var = "LISTEN_PID=" + std::string(24, '\0'); // filled in the child
    std::vector<char*> envp;
    for (auto& s : flat) {
        envp.push_back(s.data());
    }
    envp.push_back(pid_var.data());
    envp.push_back(nullptr);
    std::string daemon = "daemon";
    std::string run = "run";
    std::array<char*, 4> argv{exe.data(), daemon.data(), run.data(), nullptr};
    const pid_t child = ::fork();
    if (child == 0) {
        // Async-signal-safe only: dup2, fcntl, getpid, digits by hand, execve.
        ::dup2(listener, daemon::listen_fds_start);
        // dup2 clears close-on-exec, but not when the listener already is that descriptor,
        // as it is in a run by hand.
        ::fcntl(daemon::listen_fds_start, F_SETFD, 0);
        char* digits = pid_var.data() + std::strlen("LISTEN_PID=");
        char reversed[24];
        int n = 0;
        for (pid_t p = ::getpid(); p > 0; p /= 10) {
            reversed[n++] = static_cast<char>('0' + p % 10);
        }
        while (n > 0) {
            *digits++ = reversed[--n];
        }
        const int null = ::open("/dev/null", O_RDWR);
        ::dup2(null, 0);
        ::dup2(null, 1);
        ::execve(argv[0], argv.data(), envp.data());
        ::_exit(127);
    }
    return child;
}

/// Until a client waits at `listener`: when systemd starts the service.
inline bool client_waits(int listener) {
    pollfd waiting{.fd = listener, .events = POLLIN, .revents = 0};
    return ::poll(&waiting, 1, 60'000) == 1;
}

inline int exit_status(pid_t pid) {
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/// ulsp.socket and ulsp.service for as long as this lives: afterwards nothing listens, and no
/// daemon it started runs.
class Manager {
public:
    explicit Manager(std::filesystem::path socket)
        : socket_(std::move(socket)), listener_(listen_at(socket_)) {}

    ~Manager() {
        if (daemon_ > 0) {
            ::kill(daemon_, SIGKILL);
            ::waitpid(daemon_, nullptr, 0);
        }
        ::close(listener_);
        std::filesystem::remove(socket_);
    }

    Manager(const Manager&) = delete;
    Manager& operator=(const Manager&) = delete;
    Manager(Manager&&) = delete;
    Manager& operator=(Manager&&) = delete;

    /// Starts `exe` once a client waits; its pid. The last one must be gone by then.
    pid_t start_on_connect(const std::filesystem::path& exe,
                           const std::map<std::string, std::string>& env) {
        EXPECT_EQ(daemon_, 0) << "a service runs once";
        EXPECT_TRUE(client_waits(listener_));
        daemon_ = start_activated(exe.string(), listener_, env);
        return daemon_;
    }

    pid_t daemon() const { return daemon_; }

    /// Whether the daemon exits, with 0, before systemd would kill it (TimeoutStopSec).
    bool exits() {
        int status = 0;
        const bool gone =
            wait_until([&] { return ::waitpid(daemon_, &status, WNOHANG) == daemon_; },
                       std::chrono::seconds{25});
        if (gone) {
            daemon_ = 0;
        }
        return gone && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }

private:
    std::filesystem::path socket_;
    int listener_;
    pid_t daemon_ = 0;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_DAEMON_ACTIVATION_HPP
