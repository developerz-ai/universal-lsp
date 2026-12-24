// The transport seam on POSIX (socket.hpp): a Unix stream socket, flock(2).
// Compiled only off _WIN32 (engine/CMakeLists.txt); the guard leaves an empty
// unit for a tool that lists every tracked source.
#if !defined(_WIN32)
#include "daemon/socket.hpp"
#include "engine/core/error.hpp"
#include "engine/daemon/protocol.hpp"

#include <asio/local/stream_protocol.hpp>
#include <asio/steady_timer.hpp>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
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

OwnedHandle open_lock_file(const fs::path& file) {
    const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        throw core::IoError("daemon::FileLock",
                            "cannot open '" + file.string() + "': " + os_error(),
                            "check the runtime directory's permissions");
    }
    return OwnedHandle(fd);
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

std::optional<FileLock> FileLock::try_lock(const fs::path& file) {
    OwnedHandle fd = open_lock_file(file);
    if (::flock(fd.get(), LOCK_EX | LOCK_NB) != 0) {
        return std::nullopt;
    }
    return FileLock(std::move(fd));
}

FileLock FileLock::lock(const fs::path& file) {
    OwnedHandle fd = open_lock_file(file);
    while (::flock(fd.get(), LOCK_EX) != 0) {
        if (errno != EINTR) {
            throw core::IoError("daemon::FileLock",
                                "cannot lock '" + file.string() + "': " + os_error(),
                                "check the runtime directory");
        }
    }
    return FileLock(std::move(fd));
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

void limit_waits(NativeHandle stream, std::chrono::milliseconds patience) {
    const auto seconds = std::chrono::floor<std::chrono::seconds>(patience);
    timeval limit{};
    limit.tv_sec = static_cast<decltype(limit.tv_sec)>(seconds.count());
    limit.tv_usec =
        static_cast<decltype(limit.tv_usec)>(std::chrono::microseconds(patience - seconds).count());
    ::setsockopt(stream, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    ::setsockopt(stream, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
}

void close_write(NativeHandle stream) {
    ::shutdown(stream, SHUT_WR);
}

std::optional<int> forward_stdio(NativeHandle stream) {
    std::array<char, transport::read_chunk> buffer{};
    SessionEnd end;
    bool input_open = true;
    for (;;) {
        std::array<pollfd, 2> fds{{{stream, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}}};
        const int ready = ::poll(fds.data(), input_open ? 2 : 1, -1);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            return 1;
        }
        if ((fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            const ssize_t got = ::read(stream, buffer.data(), buffer.size());
            if (got < 0 && errno == EINTR) {
                continue;
            }
            if (got <= 0) {
                return end.exit_code();
            }
            if (!write_all(STDOUT_FILENO, end.take(std::string_view(
                                              buffer.data(), static_cast<std::size_t>(got))))) {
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
                close_write(stream); // EOF: the daemon answers what is in flight, then closes
                continue;
            }
            // A daemon that closed takes nothing; what it said last is still to be read.
            input_open =
                write_all(stream, std::string_view(buffer.data(), static_cast<std::size_t>(got)));
        }
    }
}

} // namespace ulsp::daemon
#endif
