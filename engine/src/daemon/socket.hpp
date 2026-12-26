// Private to the daemon: THE transport seam between the shim and the daemon,
// and the only place in the product that touches a socket or a named pipe
// (ADR 0013 — local only, never a network port). Everything above it (server,
// shim, their tests) is one code path on every platform; below it:
//
//   POSIX    (socket_posix.cpp)  a Unix stream socket at the rendezvous path,
//            0600 in a 0700 dir; shutdown(SHUT_WR) half-closes.
//   Windows  (socket_win.cpp)    a message-mode named pipe `\\.\pipe\<pipe_name>`
//            with a DACL granting the current user alone. A named pipe has no
//            half-close: `close_write` sends a zero-length message, which the
//            daemon's read completes with 0 bytes — the end of input
//            (transport::StreamConnection treats it as such).
//
// The contract both sides keep (tests/engine/daemon/local_stream_test.cpp runs
// it on both): connect to nothing is nullopt, not an error; after
// `close_write` the peer reads end-of-input and can still answer; a closed
// listener is no longer reachable.
#ifndef ULSP_ENGINE_SRC_DAEMON_SOCKET_HPP
#define ULSP_ENGINE_SRC_DAEMON_SOCKET_HPP

#include "transport/stream_connection.hpp"

#include <asio/io_context.hpp>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

namespace ulsp::daemon {

/// A connected local stream's OS handle: a descriptor, or a pipe HANDLE.
#if defined(_WIN32)
using NativeHandle = void*;
inline constexpr NativeHandle no_handle = nullptr;
#else
using NativeHandle = int;
inline constexpr NativeHandle no_handle = -1;
#endif

/// Owns a connected stream's handle; closes it once.
class OwnedHandle {
public:
    OwnedHandle() noexcept = default;

    explicit OwnedHandle(NativeHandle handle) noexcept : handle_(handle) {}

    ~OwnedHandle();
    OwnedHandle(const OwnedHandle&) = delete;
    OwnedHandle& operator=(const OwnedHandle&) = delete;
    OwnedHandle(OwnedHandle&& other) noexcept;
    OwnedHandle& operator=(OwnedHandle&& other) noexcept;

    NativeHandle get() const noexcept { return handle_; }

    NativeHandle release() noexcept;

private:
    NativeHandle handle_ = no_handle;
};

/// The local stream listening at the rendezvous `path`.
class Listener {
public:
    /// Removes a stale socket file first: the caller holds the instance lock,
    /// so whatever is at `path` belongs to a dead daemon. Throws IoError.
    /// `inherited`: a listening socket a service manager bound at `path`
    /// (socket_activation.hpp) — adopted as is, and never unlinked: it is the
    /// manager's, and outlives this process. POSIX only (ConfigError on Windows).
    Listener(asio::io_context& io, const std::filesystem::path& path,
             std::optional<int> inherited = std::nullopt);
    ~Listener();
    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;
    Listener(Listener&&) = delete;
    Listener& operator=(Listener&&) = delete;

    /// Accepts connections until `close`; `on_accept` gets each one, already
    /// registered with the I/O context, on the I/O thread.
    void start(std::function<void(transport::NativeStream)> on_accept);

    /// Stops accepting and withdraws the rendezvous if it is still ours (never
    /// an inherited socket's). Safe from inside `on_accept`.
    void close();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

/// A connected stream, or nullopt when nothing listens at `path`.
std::optional<OwnedHandle> connect_local(const std::filesystem::path& path);

/// Blocking I/O on a connected stream (either end; safe on a handle the I/O
/// context also serves). `read_some`: bytes read, 0 at the end of the stream
/// or on an error.
std::size_t read_some(NativeHandle stream, std::span<char> buffer);

/// Reads one `\n`-terminated line (without it), byte by byte so nothing after
/// it is consumed. Nullopt on EOF or error before the newline, or past `max`.
std::optional<std::string> read_line(NativeHandle stream, std::size_t max);

/// Writes all of `bytes`; false on error.
bool write_all(NativeHandle stream, std::string_view bytes);

/// From now on a read or a write on `stream` that waits longer than `patience`
/// fails: a socket timeout on POSIX; on Windows the overlapped operation is
/// cancelled and drained, and the call fails with ERROR_TIMEOUT. Nullopt: it
/// waits as long as it takes, as at first.
void limit_waits(NativeHandle stream, std::optional<std::chrono::milliseconds> patience);

/// Ends the write half: the peer reads end-of-input while this side can still
/// read its answers.
void close_write(NativeHandle stream);

/// Ends what another thread is in the middle of on `stream`, a read or a write. It
/// stays open: that is its owner's.
void break_off(NativeHandle stream);

/// Ends and joins `worker`, which may be in a read of `ClientEnds` with its stop
/// token, or, where that is not `no_handle`, in a write to `stream`.
void stop_worker(std::jthread& worker, NativeHandle stream);

/// The client's side of a shim: the two ends it was started with. `read` and
/// `write` may run at once, on two threads.
class ClientEnds {
public:
    /// This process's stdin and stdout.
    ClientEnds();
    /// Borrowed: they are the caller's to close, after this.
    ClientEnds(NativeHandle in, NativeHandle out);
    ~ClientEnds();
    ClientEnds(const ClientEnds&) = delete;
    ClientEnds& operator=(const ClientEnds&) = delete;
    ClientEnds(ClientEnds&&) = delete;
    ClientEnds& operator=(ClientEnds&&) = delete;

    /// Bytes read; 0 at the end of the input, on an error, or once `stop` is asked for.
    std::size_t read(std::span<char> buffer, const std::stop_token& stop);

    /// Writes all of `bytes`; false when the client does not take them any more.
    bool write(std::string_view bytes);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Pure: the Windows pipe name for the rendezvous `path` of user `user` (a
/// SID string): `ulsp-<16 hex digits>`, a stable hash of both, so a shim and
/// a daemon of different versions still meet, and two runtime directories (two
/// test fixtures) never do. Compiled everywhere so it is tested everywhere.
std::string pipe_name(const std::filesystem::path& path, std::string_view user);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SOCKET_HPP
