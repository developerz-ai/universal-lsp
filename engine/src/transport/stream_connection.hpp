// Private to the engine: one framed byte stream over Asio — stdin/stdout in
// runner mode, a socketpair in tests, a daemon connection (one duplex stream:
// a Unix socket, or a Windows named pipe instance, which cannot be duplicated
// into a second I/O object).
//
// Runs on the I/O thread (the one thread calling `io_context::run`): it reads,
// decodes frames and hands each body to `on_message`; it frames and writes
// what `send` queues, in order. `send` and `close` are safe from any thread —
// they post to the I/O thread, which is the write strand.
//
// The connection holds the I/O loop open until `close()`: input EOF alone does
// not end it, because responses to requests still on workers must go out.
//
// A peer that sends and does not read is read no further: while more than `max_unsent`
// bytes of answers wait for it, or `hold_while` says so, what it sent stays in the
// stream, and then it waits itself. No answer is dropped, and one larger than the limit
// still goes out.
//
// End of input is EOF, a read error, or a read that completes with zero bytes
// and no error — which POSIX never produces and a Windows message-mode pipe
// produces for the peer's zero-length message: the named pipe's half-close
// (daemon/socket.hpp).
#ifndef ULSP_ENGINE_SRC_TRANSPORT_STREAM_CONNECTION_HPP
#define ULSP_ENGINE_SRC_TRANSPORT_STREAM_CONNECTION_HPP

#include "engine/core/log.hpp"
#include "engine/transport/framing.hpp"

#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>

#if defined(_WIN32)
#include <asio/windows/stream_handle.hpp>
#else
#include <asio/posix/stream_descriptor.hpp>
#endif

#include <atomic>
#include <cstddef>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ulsp::transport {

#if defined(_WIN32)
// Requires handles opened for overlapped I/O.
using NativeStream = asio::windows::stream_handle;
#else
using NativeStream = asio::posix::stream_descriptor;
#endif

/// The most one read takes. A peer writing messages of at most this size never
/// overruns a message-mode pipe read (daemon/socket.hpp's pump).
inline constexpr std::size_t read_chunk = std::size_t{64} << 10;

/// Answers that wait for a peer before nothing more is read from it. One that reads as
/// it asks is never near it: the largest answers are a few megabytes.
inline constexpr std::size_t max_unsent = std::size_t{16} << 20;

class StreamConnection {
public:
    using MessageFn = std::function<void(std::string_view body)>;
    using EventFn = std::function<void()>;

    StreamConnection(asio::io_context& io, NativeStream input, NativeStream output, Framing framing,
                     core::Logger& log);
    /// One stream read and written at once. End of input does not close it
    /// (the answers still go out on it); the connection's end does.
    StreamConnection(asio::io_context& io, NativeStream duplex, Framing framing, core::Logger& log);
    ~StreamConnection() = default;
    StreamConnection(const StreamConnection&) = delete;
    StreamConnection& operator=(const StreamConnection&) = delete;
    StreamConnection(StreamConnection&&) = delete;
    StreamConnection& operator=(StreamConnection&&) = delete;

    /// Reads no message while `full()` is true, which it asks on the I/O thread. Whoever
    /// makes it false again calls `resume`. Set before `start`.
    void hold_while(std::function<bool()> full) { full_ = std::move(full); }

    /// Reads on if nothing holds it back any more. Any thread.
    void resume();

    /// Starts reading. `on_input_end` fires once, on the I/O thread, at EOF, a
    /// read error or a framing error; `on_closed` once the connection finished.
    void start(MessageFn on_message, EventFn on_input_end, EventFn on_closed);

    /// Queues one message body. Dropped once the connection has closed.
    void send(std::string body);

    /// Stops reading, flushes queued writes, writes `last` as it is, unframed, then
    /// releases the I/O loop. Of two calls the first one's `last` counts.
    void close(std::string last = {});

    /// Closes without the queued writes: a peer that reads nothing never takes them.
    void abort();

    /// A malformed frame, an oversize message or one that `on_message` threw at ended
    /// the input. I/O thread, or after `run`.
    bool protocol_failed() const noexcept { return protocol_failed_; }

private:
    void read_next();
    void on_read(const std::error_code& error, std::size_t bytes);
    bool held() const;
    void take_messages(std::string_view read);
    void next_turn();
    void take_on();
    void end_input();
    void write_next();
    void finish();

    NativeStream& output() noexcept { return output_ ? *output_ : input_; }

    asio::io_context& io_;
    asio::executor_work_guard<asio::io_context::executor_type> guard_;
    NativeStream input_;
    std::optional<NativeStream> output_; // nullopt: `input_` is duplex
    FrameDecoder decoder_;
    core::Logger& log_;
    std::vector<char> buffer_;

    struct Write {
        std::string frame;
        std::size_t body; // what `send` counted
    };

    std::deque<Write> writes_;
    /// Of every body sent and not written yet, from the call of `send` on.
    std::atomic<std::size_t> unsent_ = 0;
    std::function<bool()> full_;
    std::string last_; // `close`'s, until it is queued behind them
    MessageFn on_message_;
    EventFn on_input_end_;
    EventFn on_closed_;
    // I/O-thread state.
    bool input_ended_ = false;
    bool read_all_ = false; // the peer's end was seen; what came before it may still wait
    bool paused_ = false;   // messages may wait in the decoder, and no read is under way
    bool reading_ = false;
    bool writing_ = false;
    bool closing_ = false;
    bool finished_ = false;
    bool protocol_failed_ = false;
};

} // namespace ulsp::transport

#endif // ULSP_ENGINE_SRC_TRANSPORT_STREAM_CONNECTION_HPP
