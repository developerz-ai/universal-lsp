// Private to the daemon: the only place in the product that touches a
// socket or a named pipe (ADR 0013 — local only, never a network port), and
// the advisory file locks the daemon and the shim coordinate with.
#ifndef ULSP_ENGINE_SRC_DAEMON_SOCKET_HPP
#define ULSP_ENGINE_SRC_DAEMON_SOCKET_HPP

#include <asio/io_context.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace ulsp::daemon {

/// An exclusive advisory lock on a file (created 0600), released on destruction
/// or when the process dies — however it dies.
class FileLock {
public:
    /// Nullopt when another holder has it.
    static std::optional<FileLock> try_lock(const std::filesystem::path& file);
    /// Waits for it.
    static FileLock lock(const std::filesystem::path& file);

    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    FileLock(FileLock&& other) noexcept;
    FileLock& operator=(FileLock&& other) noexcept;

private:
    explicit FileLock(int fd) noexcept : fd_(fd) {}

    int fd_ = -1;
};

/// A local stream socket listening at `path` (mode 0600, inside a 0700 dir).
class Listener {
public:
    /// Removes a stale socket file first: the caller holds the instance lock,
    /// so whatever is at `path` belongs to a dead daemon. Throws IoError.
    /// `inherited`: a listening socket a service manager bound at `path`
    /// (socket_activation.hpp) — adopted as is, and never unlinked: it is the
    /// manager's, and outlives this process.
    Listener(asio::io_context& io, const std::filesystem::path& path,
             std::optional<int> inherited = std::nullopt);
    ~Listener();
    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;
    Listener(Listener&&) = delete;
    Listener& operator=(Listener&&) = delete;

    /// Accepts connections until `close`; `on_accept` gets each one's descriptor.
    void start(std::function<void(int fd)> on_accept);

    /// Stops accepting and unlinks the socket file if it is still ours (never
    /// an inherited one's).
    void close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// A connected descriptor, or nullopt when nothing listens at `path`.
std::optional<int> connect_local(const std::filesystem::path& path);

/// Reads one `\n`-terminated line (without it) from a blocking descriptor,
/// byte by byte so nothing after it is consumed. Nullopt on EOF or error
/// before the newline, or past `max` bytes.
std::optional<std::string> read_line(int fd, std::size_t max);

/// Writes all of `bytes`; false on error.
bool write_all(int fd, std::string_view bytes);

/// Ends the write half of a connected local socket: the peer reads EOF while
/// this side can still read its answers.
void close_write(int fd);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SOCKET_HPP
