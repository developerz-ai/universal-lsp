// Private to the engine: one framed byte stream over Asio — stdin/stdout in
// runner mode, a socketpair in tests, the daemon socket later (slice 16).
//
// Runs on the I/O thread (the one thread calling `io_context::run`): it reads,
// decodes frames and hands each body to `on_message`; it frames and writes
// what `send` queues, in order. `send` and `close` are safe from any thread —
// they post to the I/O thread, which is the write strand.
//
// The connection holds the I/O loop open until `close()`: input EOF alone does
// not end it, because responses to requests still on workers must go out.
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

#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::transport {

#if defined(_WIN32)
// Untested: needs handles opened for overlapped I/O, which inherited console
// pipes usually are not. Compiled so the Windows port starts from code.
using NativeStream = asio::windows::stream_handle;
#else
using NativeStream = asio::posix::stream_descriptor;
#endif

class StreamConnection {
public:
    using MessageFn = std::function<void(std::string_view body)>;
    using EventFn = std::function<void()>;

    StreamConnection(asio::io_context& io, NativeStream input, NativeStream output, Framing framing,
                     core::Logger& log);
    ~StreamConnection() = default;
    StreamConnection(const StreamConnection&) = delete;
    StreamConnection& operator=(const StreamConnection&) = delete;
    StreamConnection(StreamConnection&&) = delete;
    StreamConnection& operator=(StreamConnection&&) = delete;

    /// Starts reading. `on_input_end` fires once, on the I/O thread, at EOF, a
    /// read error or a framing error; `on_closed` once the connection finished.
    void start(MessageFn on_message, EventFn on_input_end, EventFn on_closed);

    /// Queues one message body. Dropped once the connection has closed.
    void send(std::string body);

    /// Stops reading, flushes queued writes, then releases the I/O loop.
    void close();

    /// A malformed frame or an oversize message ended the input. Read after `run`.
    bool protocol_failed() const noexcept { return protocol_failed_; }

private:
    void read_next();
    void on_read(const std::error_code& error, std::size_t bytes);
    void end_input();
    void write_next();
    void finish();

    asio::io_context& io_;
    asio::executor_work_guard<asio::io_context::executor_type> guard_;
    NativeStream input_;
    NativeStream output_;
    FrameDecoder decoder_;
    core::Logger& log_;
    std::vector<char> buffer_;
    std::deque<std::string> writes_;
    MessageFn on_message_;
    EventFn on_input_end_;
    EventFn on_closed_;
    // I/O-thread state.
    bool input_ended_ = false;
    bool writing_ = false;
    bool closing_ = false;
    bool finished_ = false;
    bool protocol_failed_ = false;
};

} // namespace ulsp::transport

#endif // ULSP_ENGINE_SRC_TRANSPORT_STREAM_CONNECTION_HPP
