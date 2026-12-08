#include "daemon/socket.hpp"

#include "engine/core/error.hpp"

#include <cerrno>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#include <sddl.h>
#include <windows.h>
#else
#include <asio/local/stream_protocol.hpp>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;

} // namespace

#if defined(_WIN32)

// Windows: the rendezvous is `\\.\pipe\ulsp-<user>`, created with a DACL that
// grants the owner alone (SDDL D:P(A;;GA;;;OW)). Compiled, not yet served: the
// daemon refuses on Windows with the fix (runner mode), see Listener.

namespace {

HANDLE owner_only_pipe(const std::wstring& name) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (::ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)", SDDL_REVISION_1,
                                                               &descriptor, nullptr) == 0) {
        throw core::IoError("daemon::Listener", "cannot build the owner-only pipe DACL",
                            "report the Windows version");
    }
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    HANDLE pipe =
        ::CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                           PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES,
                           64 * 1024, 64 * 1024, 0, &attributes);
    ::LocalFree(descriptor);
    return pipe;
}

} // namespace

struct Listener::Impl {
    HANDLE pipe = INVALID_HANDLE_VALUE;
};

Listener::Listener(asio::io_context& /*io*/, const fs::path& path, std::optional<int> /*inherited*/)
    : impl_(new Impl) {
    impl_->pipe = owner_only_pipe(L"\\\\.\\pipe\\ulsp-" + path.stem().wstring());
    ::CloseHandle(impl_->pipe);
    impl_->pipe = INVALID_HANDLE_VALUE;
    throw core::ConfigError("daemon::Listener", "the shared daemon is not served on Windows yet",
                            "run `ulsp serve --mcp --no-daemon` (runner mode)");
}

Listener::~Listener() {
    if (impl_ && impl_->pipe != INVALID_HANDLE_VALUE) {
        ::CloseHandle(impl_->pipe);
    }
}

void Listener::start(std::function<void(int)> /*on_accept*/) {}

void Listener::close() {}

std::optional<int> connect_local(const fs::path& /*path*/) {
    return std::nullopt;
}

std::optional<FileLock> FileLock::try_lock(const fs::path& /*file*/) {
    return std::nullopt;
}

FileLock FileLock::lock(const fs::path& file) {
    throw core::ConfigError("daemon::FileLock", "'" + file.string() + "': no daemon on Windows yet",
                            "run with --no-daemon");
}

FileLock::~FileLock() = default;

std::optional<std::string> read_line(int /*fd*/, std::size_t /*max*/) {
    return std::nullopt;
}

bool write_all(int /*fd*/, std::string_view /*bytes*/) {
    return false;
}

void close_write(int /*fd*/) {}

#else

namespace {

std::string os_error() {
    return std::system_category().message(errno);
}

int open_lock_file(const fs::path& file) {
    const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        throw core::IoError("daemon::FileLock",
                            "cannot open '" + file.string() + "': " + os_error(),
                            "check the runtime directory's permissions");
    }
    return fd;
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

std::optional<FileLock> FileLock::try_lock(const fs::path& file) {
    const int fd = open_lock_file(file);
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        return std::nullopt;
    }
    return FileLock(fd);
}

FileLock FileLock::lock(const fs::path& file) {
    const int fd = open_lock_file(file);
    while (::flock(fd, LOCK_EX) != 0) {
        if (errno != EINTR) {
            ::close(fd);
            throw core::IoError("daemon::FileLock",
                                "cannot lock '" + file.string() + "': " + os_error(),
                                "check the runtime directory");
        }
    }
    return FileLock(fd);
}

FileLock::~FileLock() {
    if (fd_ >= 0) {
        ::close(fd_);
    }
}

struct Listener::Impl {
    asio::local::stream_protocol::acceptor acceptor;
    fs::path path;
    /// 0: not ours to unlink (inherited).
    ino_t inode = 0;
    std::function<void(int)> on_accept;

    explicit Impl(asio::io_context& io) : acceptor(io) {}

    void accept_next() {
        acceptor.async_accept(
            [this](const std::error_code& error, asio::local::stream_protocol::socket socket) {
                if (error) {
                    return; // closed, or out of descriptors: the daemon keeps its sessions
                }
                on_accept(socket.release());
                accept_next();
            });
    }
};

Listener::Listener(asio::io_context& io, const fs::path& path, std::optional<int> inherited)
    : impl_(new Impl(io)) {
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
    if (::chmod(path.c_str(), 0600) != 0) {
        throw core::IoError("daemon::Listener",
                            "cannot chmod 0600 '" + path.string() + "': " + os_error(),
                            "check the runtime directory's owner");
    }

    struct stat st {};

    if (::stat(path.c_str(), &st) == 0) {
        impl_->inode = st.st_ino;
    }
    impl_->acceptor.listen(asio::socket_base::max_listen_connections);
}

Listener::~Listener() {
    close();
}

void Listener::start(std::function<void(int)> on_accept) {
    impl_->on_accept = std::move(on_accept);
    impl_->accept_next();
}

void Listener::close() {
    if (!impl_->acceptor.is_open()) {
        return;
    }
    std::error_code ignored;
    impl_->acceptor.close(ignored);

    struct stat st {};

    // A successor may already listen at the same path: unlink only our own file.
    if (impl_->inode != 0 && ::stat(impl_->path.c_str(), &st) == 0 && st.st_ino == impl_->inode) {
        fs::remove(impl_->path, ignored);
    }
}

std::optional<int> connect_local(const fs::path& path) {
    const sockaddr_un address = address_of(path);
#if defined(SOCK_CLOEXEC)
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else // macOS has no SOCK_CLOEXEC: set it right after (not atomic against a fork)
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd >= 0 && ::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
        const std::string error = os_error();
        ::close(fd);
        throw core::IoError("daemon::connect_local", "fcntl(FD_CLOEXEC) failed: " + error,
                            "report the platform");
    }
#endif
    if (fd < 0) {
        throw core::IoError("daemon::connect_local", "socket() failed: " + os_error(),
                            "raise the descriptor limit");
    }
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
        ::close(fd);
        return std::nullopt;
    }
    return fd;
}

std::optional<std::string> read_line(int fd, std::size_t max) {
    std::string line;
    char c = 0;
    while (line.size() <= max) {
        const ssize_t got = ::read(fd, &c, 1);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            return std::nullopt;
        }
        if (c == '\n') {
            return line;
        }
        line += c;
    }
    return std::nullopt;
}

bool write_all(int fd, std::string_view bytes) {
    while (!bytes.empty()) {
        const ssize_t put = ::write(fd, bytes.data(), bytes.size());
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

void close_write(int fd) {
    ::shutdown(fd, SHUT_WR);
}

#endif

FileLock::FileLock(FileLock&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

FileLock& FileLock::operator=(FileLock&& other) noexcept {
    FileLock taken(std::move(other));
    std::swap(fd_, taken.fd_); // `taken` releases what this held
    return *this;
}

} // namespace ulsp::daemon
