// The daemon's sessions: every connection past its handshake, what serves it, and the
// worker pool they share. One I/O thread carries them all, so it never waits for one of
// them. A session ends in steps:
//
//   over    its client left or said so, or the daemon drains: what is in flight is
//           answered, then the exit code said (`encode_ending`) and the stream closed. One
//           that goes on at the next daemon is told no exit code (relay.hpp)
//   closed  whatever still runs for it is told to stop
//   idle    nothing does: its front-end goes, on a worker. It waits for the thread that
//           publishes diagnostics, which may be in the middle of a large file, or of a
//           disk that does not answer
//   gone    back on the I/O thread; with the last session go the pool's threads
//
// Everything here is called on the I/O thread.
#ifndef ULSP_ENGINE_SRC_DAEMON_SESSIONS_HPP
#define ULSP_ENGINE_SRC_DAEMON_SESSIONS_HPP

#include "engine/core/interactive_pool.hpp"
#include "engine/core/log.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/session/front_end.hpp"
#include "transport/stream_connection.hpp"

#include <asio/io_context.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>

namespace ulsp::daemon {

/// What becomes of the sessions of a daemon that listens no more.
enum class Parting : std::uint8_t {
    stays,   // each is served here until it is over
    goes_on, // an MCP session at the next daemon, where its shim takes it; an editor's ends
    ends,    // somebody said `ulsp daemon stop`
};

class Sessions {
public:
    /// `gone` is called after each session that went.
    Sessions(asio::io_context& io, core::Logger& log, std::function<void()> gone);
    ~Sessions();
    Sessions(const Sessions&) = delete;
    Sessions& operator=(const Sessions&) = delete;
    Sessions(Sessions&&) = delete;
    Sessions& operator=(Sessions&&) = delete;

    /// Serves `client` (lsp or mcp) on `stream` from here on.
    void open(transport::NativeStream stream, ClientKind client,
              const session::FrontEndContext& context);

    /// Every session is over, here (`goes_on`) or altogether (`ends`).
    void close_all(Parting parting);

    /// The MCP sessions go on at the next daemon; an editor's stays.
    void leave_mcp_to_the_next();

    /// Closes every session now: what is in flight is cancelled, and a client that does
    /// not read misses what was still to be written to it, its exit code too.
    void abort_all();

    bool empty() const noexcept { return connections_.empty(); }

    std::size_t count() const noexcept { return connections_.size(); }

    std::size_t count(ClientKind client) const;

    /// The pool's threads: none while there is no session.
    std::size_t workers() const noexcept { return pool_ ? pool_->size() : 0; }

    /// InteractivePool::release_free_heaps.
    void release_free_heaps();

private:
    struct Connection;

    void close_when_idle(std::uint64_t id);
    void on_idle(std::uint64_t id);
    void on_closed(std::uint64_t id);
    void remove(std::uint64_t id);

    asio::io_context& io_;
    core::Logger& log_;
    std::function<void()> gone_;
    std::optional<core::InteractivePool> pool_; // while there is a session
    std::map<std::uint64_t, std::unique_ptr<Connection>> connections_;
    std::uint64_t next_id_ = 0;
};

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SESSIONS_HPP
