#include "update/socket.hpp"

#include "engine/core/once.hpp"

#include <algorithm>
#include <memory>
#include <string_view>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#endif

namespace ulsp::update {
namespace {

#if defined(_WIN32)
using Native = SOCKET;
constexpr std::intptr_t invalid = -1;
constexpr int timed_out = WSAETIMEDOUT;

Native native(std::intptr_t handle) {
    return static_cast<Native>(handle);
}

int last_error() {
    return WSAGetLastError();
}

std::string describe(int code) {
    return "WSA error " + std::to_string(code);
}

void close_native(std::intptr_t handle) {
    ::closesocket(native(handle));
}

bool set_nonblocking(Native s, bool on) {
    u_long mode = on ? 1 : 0;
    // FIONBIO is an unsigned long bit pattern; ioctlsocket takes it as a long.
    return ::ioctlsocket(s, static_cast<long>(FIONBIO), &mode) == 0;
}

bool in_progress(int code) {
    return code == WSAEWOULDBLOCK;
}

int address_length(const addrinfo& ai) {
    return static_cast<int>(ai.ai_addrlen);
}

int poll_one(Native s, short events, int timeout_ms) {
    WSAPOLLFD p{s, events, 0};
    return ::WSAPoll(&p, 1, timeout_ms);
}

/// Winsock must be started once per process before any socket call.
void start_winsock() {
    static core::Once once;
    once.call([] {
        WSADATA data{};
        if (::WSAStartup(MAKEWORD(2, 2), &data) != 0) {
            throw core::IoError("update::socket", "WSAStartup failed",
                                "report the Windows version; Winsock 2.2 is required");
        }
    });
}
#else
using Native = int;
constexpr std::intptr_t invalid = -1;
constexpr int timed_out = ETIMEDOUT;

Native native(std::intptr_t handle) {
    return static_cast<Native>(handle);
}

int last_error() {
    return errno;
}

std::string describe(int code) {
    return std::strerror(code);
}

void close_native(std::intptr_t handle) {
    ::close(native(handle));
}

bool set_nonblocking(Native s, bool on) {
    const int flags = ::fcntl(s, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    return ::fcntl(s, F_SETFL, on ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK)) == 0;
}

bool in_progress(int code) {
    return code == EINPROGRESS;
}

socklen_t address_length(const addrinfo& ai) {
    return ai.ai_addrlen;
}

int poll_one(Native s, short events, int timeout_ms) {
    pollfd p{s, events, 0};
    return ::poll(&p, 1, timeout_ms);
}

void start_winsock() {}
#endif

int millis(std::chrono::milliseconds timeout) {
    return static_cast<int>(std::min<std::chrono::milliseconds::rep>(timeout.count(), 1 << 30));
}

core::IoError connect_error(const std::string& host, std::uint16_t port,
                            const std::string& problem) {
    return core::IoError("update::socket",
                         "cannot connect to " + host + ":" + std::to_string(port) + ": " + problem,
                         "check the network and any proxy; `ulsp update` needs direct HTTPS "
                         "access to github.com");
}

struct AddrInfoFree {
    void operator()(addrinfo* list) const noexcept { ::freeaddrinfo(list); }
};

/// One non-blocking connect bounded by `timeout_ms`; the socket ends blocking. 0, or the error
/// that stopped it: for one that came later the last error of the thread is still "in progress".
int connect_one(Native s, const addrinfo& ai, int timeout_ms) {
    if (!set_nonblocking(s, true)) {
        return last_error();
    }
    if (::connect(s, ai.ai_addr, address_length(ai)) != 0) {
        if (const int error = last_error(); !in_progress(error)) {
            return error;
        }
        if (const int ready = poll_one(s, POLLOUT, timeout_ms); ready <= 0) {
            return ready == 0 ? timed_out : last_error();
        }
        int error = 0;
        socklen_t length = sizeof(error);
        if (::getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) != 0) {
            return last_error();
        }
        if (error != 0) {
            return error;
        }
    }
    return set_nonblocking(s, false) ? 0 : last_error();
}

} // namespace

core::Result<TcpSocket> TcpSocket::connect(const std::string& host, std::uint16_t port,
                                           std::chrono::milliseconds timeout) {
    start_winsock();
    std::string name = host;
    if (name.starts_with('[') && name.ends_with(']')) {
        name = name.substr(1, name.size() - 2);
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    const std::string service = std::to_string(port);
    if (const int rc = ::getaddrinfo(name.c_str(), service.c_str(), &hints, &found); rc != 0) {
        return core::fail(connect_error(
            host, port, std::string("name resolution failed: ") + ::gai_strerror(rc)));
    }
    const std::unique_ptr<addrinfo, AddrInfoFree> list(found);
    std::string last = "no address";
    for (const addrinfo* ai = list.get(); ai != nullptr; ai = ai->ai_next) {
        const Native s = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (static_cast<std::intptr_t>(s) == invalid) {
            last = describe(last_error());
            continue;
        }
        TcpSocket socket(static_cast<std::intptr_t>(s));
#if defined(SO_NOSIGPIPE)
        const int on = 1;
        ::setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
        const int error = connect_one(s, *ai, millis(timeout));
        if (error == 0) {
            return socket;
        }
        last = describe(error);
    }
    return core::fail(connect_error(host, port, last));
}

TcpSocket::TcpSocket(TcpSocket&& other) noexcept : handle_(std::exchange(other.handle_, -1)) {}

TcpSocket& TcpSocket::operator=(TcpSocket&& other) noexcept {
    if (this != &other) {
        if (handle_ != invalid) {
            close_native(handle_);
        }
        handle_ = std::exchange(other.handle_, -1);
    }
    return *this;
}

TcpSocket::~TcpSocket() {
    if (handle_ != invalid) {
        close_native(handle_);
    }
}

std::ptrdiff_t TcpSocket::send(std::span<const std::uint8_t> bytes) noexcept {
#if defined(_WIN32)
    const int chunk = static_cast<int>(std::min<std::size_t>(bytes.size(), 1 << 30));
    return ::send(native(handle_), reinterpret_cast<const char*>(bytes.data()), chunk, 0);
#elif defined(MSG_NOSIGNAL)
    return ::send(native(handle_), bytes.data(), bytes.size(), MSG_NOSIGNAL);
#else
    return ::send(native(handle_), bytes.data(), bytes.size(), 0);
#endif
}

TcpSocket::Recv TcpSocket::receive(std::span<std::uint8_t> into, std::chrono::milliseconds timeout,
                                   std::size_t& got) noexcept {
    const int ready = poll_one(native(handle_), POLLIN, millis(timeout));
    if (ready == 0) {
        return Recv::timeout;
    }
    if (ready < 0) {
        return Recv::error;
    }
#if defined(_WIN32)
    const int chunk = static_cast<int>(std::min<std::size_t>(into.size(), 1 << 30));
    const int n = ::recv(native(handle_), reinterpret_cast<char*>(into.data()), chunk, 0);
#else
    const ssize_t n = ::recv(native(handle_), into.data(), into.size(), 0);
#endif
    if (n < 0) {
        return Recv::error;
    }
    if (n == 0) {
        return Recv::eof;
    }
    got = static_cast<std::size_t>(n);
    return Recv::data;
}

} // namespace ulsp::update
