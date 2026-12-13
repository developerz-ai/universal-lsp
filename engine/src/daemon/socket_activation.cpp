#include "engine/daemon/socket_activation.hpp"

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstddef>
#include <cstring>
#endif
#if defined(__APPLE__)
#include <launch.h>
#endif

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;

std::optional<std::int64_t> whole_number(std::string_view text) {
    std::int64_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size() || text.empty()) {
        return std::nullopt;
    }
    return value;
}

core::ConfigError activation_error(const std::string& problem) {
    return core::ConfigError("daemon socket activation", problem,
                             "use packaging/systemd/ulsp.socket as installed by `ulsp service "
                             "install` (one ListenStream, Accept=no)");
}

#if !defined(_WIN32)

/// The listening socket at `fd`, checked; the descriptor made close-on-exec.
int checked_listener(int fd, const fs::path& expected) {
    int type = 0;
    int listening = 0;
    socklen_t size = sizeof(type);
    const bool stream =
        ::getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &size) == 0 && type == SOCK_STREAM;
    size = sizeof(listening);
#if defined(SO_ACCEPTCONN)
    const bool accepts =
        ::getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &listening, &size) == 0 && listening != 0;
#else
    const bool accepts = true;
#endif
    sockaddr_un address{};
    socklen_t length = sizeof(address);
    const bool local = ::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) == 0 &&
                       address.sun_family == AF_UNIX;
    if (!stream || !accepts || !local) {
        throw activation_error("descriptor " + std::to_string(fd) +
                               " is not a listening local stream socket");
    }
    const auto path_bytes = static_cast<std::size_t>(length) - offsetof(sockaddr_un, sun_path);
    const std::string bound(static_cast<const char*>(address.sun_path),
                            ::strnlen(static_cast<const char*>(address.sun_path), path_bytes));
    if (fs::path(bound).lexically_normal() != expected.lexically_normal()) {
        throw activation_error("the inherited socket is bound at '" + bound +
                               "' but the shim connects to '" + expected.string() + "'");
    }
    if (::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
        throw core::IoError("daemon socket activation",
                            "cannot mark the inherited socket close-on-exec: " +
                                std::system_category().message(errno),
                            "report the platform");
    }
    return fd;
}

#endif

} // namespace

std::optional<int> parse_listen_fds(const char* listen_pid, const char* listen_fds,
                                    std::int64_t self_pid) {
    if (listen_pid == nullptr || listen_fds == nullptr) {
        return std::nullopt;
    }
    const auto pid = whole_number(listen_pid);
    if (!pid) {
        throw activation_error("LISTEN_PID='" + std::string(listen_pid) + "' is not a pid");
    }
    if (*pid != self_pid) {
        return std::nullopt; // meant for the process that started us
    }
    const auto count = whole_number(listen_fds);
    if (count != 1) {
        throw activation_error("LISTEN_FDS='" + std::string(listen_fds) +
                               "': the daemon serves exactly one socket");
    }
    return listen_fds_start;
}

std::optional<int> activated_socket(const fs::path& expected) {
#if defined(_WIN32)
    (void)expected;
    return std::nullopt;
#elif defined(__APPLE__)
    int* fds = nullptr;
    std::size_t count = 0;
    const int error = ::launch_activate_socket("Listeners", &fds, &count);
    if (error == ESRCH || error == ENOENT) {
        return std::nullopt; // not started by launchd, or by a plist without our socket
    }
    if (error != 0) {
        throw core::IoError("daemon socket activation",
                            "launch_activate_socket failed: " +
                                std::system_category().message(error),
                            "check packaging/launchd/ai.developerz.ulsp.plist");
    }
    const int fd = count == 1 ? fds[0] : -1;
    std::free(fds); // NOLINT(cppcoreguidelines-no-malloc): launchd's allocation
    if (fd < 0) {
        throw activation_error("launchd handed over " + std::to_string(count) + " sockets");
    }
    return checked_listener(fd, expected);
#else
    const auto fd =
        parse_listen_fds(std::getenv("LISTEN_PID"), std::getenv("LISTEN_FDS"), ::getpid());
    ::unsetenv("LISTEN_PID");
    ::unsetenv("LISTEN_FDS");
    ::unsetenv("LISTEN_FDNAMES");
    if (!fd) {
        return std::nullopt;
    }
    return checked_listener(*fd, expected);
#endif
}

std::optional<std::string> notify_address(const char* notify_socket) {
    if (notify_socket == nullptr || *notify_socket == '\0') {
        return std::nullopt;
    }
    std::string address(notify_socket);
    if (address.front() == '@') {
        address.front() = '\0'; // the abstract namespace
    } else if (address.front() != '/') {
        throw core::ConfigError("daemon notify",
                                "NOTIFY_SOCKET='" + address + "' is neither absolute nor @abstract",
                                "unset NOTIFY_SOCKET outside a service manager");
    }
#if !defined(_WIN32)
    if (address.size() >= sizeof(sockaddr_un::sun_path)) {
        throw core::ConfigError("daemon notify", "NOTIFY_SOCKET is longer than a socket path",
                                "unset NOTIFY_SOCKET outside a service manager");
    }
#endif
    return address;
}

bool notify_service(std::string_view state) {
    const auto address = notify_address(std::getenv("NOTIFY_SOCKET"));
    if (!address) {
        return true;
    }
#if defined(_WIN32)
    (void)state;
    return false;
#else
    sockaddr_un to{};
    to.sun_family = AF_UNIX;
    address->copy(static_cast<char*>(to.sun_path), address->size());
#if defined(SOCK_CLOEXEC)
    const core::UniqueFd fd(::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0));
#else // macOS has no SOCK_CLOEXEC; the descriptor lives for this one send
    const core::UniqueFd fd(::socket(AF_UNIX, SOCK_DGRAM, 0));
#endif
    if (!fd.valid()) {
        return false;
    }
    const auto length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + address->size());
    const ssize_t sent = ::sendto(fd.get(), state.data(), state.size(), 0,
                                  reinterpret_cast<const sockaddr*>(&to), length);
    return sent == static_cast<ssize_t>(state.size());
#endif
}

} // namespace ulsp::daemon
