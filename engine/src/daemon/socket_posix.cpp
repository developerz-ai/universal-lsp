// The transport seam on POSIX (socket.hpp): a Unix stream socket.
// Compiled only off _WIN32 (engine/CMakeLists.txt); the guard leaves an empty
// unit for a tool that lists every tracked source.
#if !defined(_WIN32)
#include "daemon/socket.hpp"
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <asio/local/stream_protocol.hpp>
#include <asio/steady_timer.hpp>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <system_error>
#include <utility>

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;

/// How long a failed accept waits before the next: long enough for descriptors
/// to come free without spinning, short next to a client's patience.
constexpr std::chrono::milliseconds accept_retry{100};

std::string os_error() {
    return std::system_category().message(errno);
}

sockaddr_un address_of(const fs::path& path) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const std::string text = path.string();
    if (text.size() >= sizeof(address.sun_path)) {
        throw core::ConfigError("daemon socket",
                                "socket path '" + text + "' is longer than the platform allows",
                                "set XDG_RUNTIME_DIR to a shorter directory");
    }
    text.copy(static_cast<char*>(address.sun_path), text.size());
    return address;
}

} // namespace

OwnedHandle::~OwnedHandle() {
    if (handle_ >= 0) {
        ::close(handle_);
    }
}

struct Listener::Impl : std::enable_shared_from_this<Impl> {
    asio::io_context& io;
    asio::local::stream_protocol::acceptor acceptor;
    fs::path path;
    /// 0: not ours to unlink (inherited).
    ino_t inode = 0;
    std::function<void(transport::NativeStream)> on_accept;

    asio::steady_timer retry;

    explicit Impl(asio::io_context& context) : io(context), acceptor(context), retry(context) {}

    /// Also the way out of a constructor that failed after it bound the path.
    ~Impl() { withdraw(); }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    void withdraw() {
        if (!acceptor.is_open()) {
            return;
        }
        std::error_code ignored;
        acceptor.close(ignored);
        retry.cancel();

        struct stat st {};

        // A successor may already listen at the same path: unlink only our own file.
        if (inode != 0 && ::stat(path.c_str(), &st) == 0 && st.st_ino == inode) {
            fs::remove(path, ignored);
        }
    }

    void accept_next() {
        acceptor.async_accept(
            [owner = weak_from_this()](const std::error_code& error,
                                       asio::local::stream_protocol::socket socket) {
                auto self = owner.lock();
                if (!self || !self->acceptor.is_open()) {
                    return;
                }
                if (error) { // out of descriptors, say: the client is still queued
                    self->accept_later();
                    return;
                }
                self->accept_next(); // first: it goes on whatever becomes of this client
                self->on_accept(transport::NativeStream(self->io, socket.release()));
            });
    }

    void accept_later() {
        retry.expires_after(accept_retry);
        retry.async_wait([owner = weak_from_this()](const std::error_code& cancelled) {
            auto self = owner.lock();
            if (!cancelled && self && self->acceptor.is_open()) {
                self->accept_next();
            }
        });
    }
};

Listener::Listener(asio::io_context& io, const fs::path& path, std::optional<int> inherited)
    : impl_(std::make_shared<Impl>(io)) {
    (void)address_of(path); // length check, with the fix in the message
    impl_->path = path;
    std::error_code ec;
    if (inherited) {
        impl_->acceptor.assign(asio::local::stream_protocol(), *inherited, ec);
        if (ec) {
            throw core::IoError("daemon::Listener",
                                "cannot adopt the inherited socket: " + ec.message(),
                                "check the service manager's socket unit");
        }
        return;
    }
    fs::remove(path, ec);
    const asio::local::stream_protocol::endpoint endpoint(path.string());
    impl_->acceptor.open(endpoint.protocol());
    impl_->acceptor.bind(endpoint, ec);
    if (ec) {
        throw core::IoError("daemon::Listener",
                            "cannot bind '" + path.string() + "': " + ec.message(),
                            "check the runtime directory; remove the file if it is stale");
    }

    struct stat st {};

    if (::stat(path.c_str(), &st) == 0) {
        impl_->inode = st.st_ino; // ours from here on: a failure below unlinks it
    }
    if (::chmod(path.c_str(), 0600) != 0) {
        throw core::IoError("daemon::Listener",
                            "cannot chmod 0600 '" + path.string() + "': " + os_error(),
                            "check the runtime directory's owner");
    }
    impl_->acceptor.listen(asio::socket_base::max_listen_connections);
}

Listener::~Listener() {
    close();
}

void Listener::start(std::function<void(transport::NativeStream)> on_accept) {
    impl_->on_accept = std::move(on_accept);
    impl_->accept_next();
}

void Listener::close() {
    impl_->withdraw();
}

std::optional<OwnedHandle> connect_local(const fs::path& path) {
    const sockaddr_un address = address_of(path);
#if defined(SOCK_CLOEXEC)
    OwnedHandle fd(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
#else // macOS has no SOCK_CLOEXEC: set it right after (not atomic against a fork)
    OwnedHandle fd(::socket(AF_UNIX, SOCK_STREAM, 0));
    if (fd.get() >= 0 && ::fcntl(fd.get(), F_SETFD, FD_CLOEXEC) != 0) {
        throw core::IoError("daemon::connect_local", "fcntl(FD_CLOEXEC) failed: " + os_error(),
                            "report the platform");
    }
#endif
    if (fd.get() < 0) {
        throw core::IoError("daemon::connect_local", "socket() failed: " + os_error(),
                            "raise the descriptor limit");
    }
    if (::connect(fd.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
        return std::nullopt;
    }
    return fd;
}

std::size_t read_some(NativeHandle stream, std::span<char> buffer) {
    for (;;) {
        const ssize_t got = ::read(stream, buffer.data(), buffer.size());
        if (got < 0 && errno == EINTR) {
            continue;
        }
        return got > 0 ? static_cast<std::size_t>(got) : 0;
    }
}

std::optional<std::string> read_line(NativeHandle stream, std::size_t max) {
    std::string line;
    char c = 0;
    while (line.size() <= max) {
        if (read_some(stream, std::span<char>(&c, 1)) == 0) {
            return std::nullopt;
        }
        if (c == '\n') {
            return line;
        }
        line += c;
    }
    return std::nullopt;
}

bool write_all(NativeHandle stream, std::string_view bytes) {
    while (!bytes.empty()) {
        const ssize_t put = ::write(stream, bytes.data(), bytes.size());
        if (put < 0 && errno == EINTR) {
            continue;
        }
        if (put <= 0) {
            return false;
        }
        bytes.remove_prefix(static_cast<std::size_t>(put));
    }
    return true;
}

void limit_waits(NativeHandle stream, std::optional<std::chrono::milliseconds> patience) {
    const auto wait = patience.value_or(std::chrono::milliseconds{0}); // 0: no limit
    const auto seconds = std::chrono::floor<std::chrono::seconds>(wait);
    timeval limit{};
    limit.tv_sec = static_cast<decltype(limit.tv_sec)>(seconds.count());
    limit.tv_usec =
        static_cast<decltype(limit.tv_usec)>(std::chrono::microseconds(wait - seconds).count());
    ::setsockopt(stream, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    ::setsockopt(stream, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
}

void close_write(NativeHandle stream) {
    ::shutdown(stream, SHUT_WR);
}

void break_off(NativeHandle stream) {
    ::shutdown(stream, SHUT_RDWR);
}

void stop_worker(std::jthread& worker, NativeHandle stream) {
    worker.request_stop(); // ends a read of the client
    if (stream != no_handle) {
        break_off(stream);
    }
    worker.join();
}

struct ClientEnds::Impl {
    Impl(NativeHandle input, NativeHandle output) : in(input), out(output) {
        std::array<int, 2> ends{-1, -1};
        if (::pipe(ends.data()) != 0) {
            throw core::IoError("daemon::ClientEnds", "pipe() failed: " + os_error(),
                                "raise the descriptor limit");
        }
        woken = core::UniqueFd(ends[0]);
        wake = core::UniqueFd(ends[1]);
        for (const int end : ends) { // macOS has no pipe2; the shim starts a daemon
            if (::fcntl(end, F_SETFD, FD_CLOEXEC) != 0) {
                throw core::IoError("daemon::ClientEnds", "fcntl(FD_CLOEXEC) failed: " + os_error(),
                                    "report the platform");
            }
        }
    }

    NativeHandle in;
    NativeHandle out;
    core::UniqueFd woken; // readable once a read of the client is to end
    core::UniqueFd wake;
};

ClientEnds::ClientEnds() : ClientEnds(STDIN_FILENO, STDOUT_FILENO) {}

ClientEnds::ClientEnds(NativeHandle in, NativeHandle out)
    : impl_(std::make_unique<Impl>(in, out)) {}

ClientEnds::~ClientEnds() = default;

std::size_t ClientEnds::read(std::span<char> buffer, const std::stop_token& stop) {
    const std::stop_callback ends(stop, [this] { write_all(impl_->wake.get(), "x"); });
    std::array<pollfd, 2> fds{{{impl_->in, POLLIN, 0}, {impl_->woken.get(), POLLIN, 0}}};
    while (::poll(fds.data(), fds.size(), -1) < 0) {
        if (errno != EINTR) {
            return 0;
        }
    }
    return fds[1].revents != 0 ? 0 : read_some(impl_->in, buffer);
}

bool ClientEnds::write(std::string_view bytes) {
    return write_all(impl_->out, bytes);
}

} // namespace ulsp::daemon
#endif
