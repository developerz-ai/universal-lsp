#include "transport/stream_connection.hpp"

#include "engine/core/error.hpp"

#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/post.hpp>
#include <asio/write.hpp>

#include <utility>

namespace ulsp::transport {
StreamConnection::StreamConnection(asio::io_context& io, NativeStream input, NativeStream output,
                                   Framing framing, core::Logger& log)
    : io_(io), guard_(asio::make_work_guard(io)), input_(std::move(input)),
      output_(std::move(output)), decoder_(framing), log_(log), buffer_(read_chunk) {}

StreamConnection::StreamConnection(asio::io_context& io, NativeStream duplex, Framing framing,
                                   core::Logger& log)
    : io_(io), guard_(asio::make_work_guard(io)), input_(std::move(duplex)), decoder_(framing),
      log_(log), buffer_(read_chunk) {}

void StreamConnection::start(MessageFn on_message, EventFn on_input_end, EventFn on_closed) {
    on_message_ = std::move(on_message);
    on_input_end_ = std::move(on_input_end);
    on_closed_ = std::move(on_closed);
    asio::post(io_, [this] { read_next(); });
}

void StreamConnection::read_next() {
    if (input_ended_) {
        return;
    }
    reading_ = true;
    input_.async_read_some(
        asio::buffer(buffer_),
        [this](const std::error_code& error, std::size_t bytes) { on_read(error, bytes); });
}

void StreamConnection::on_read(const std::error_code& error, std::size_t bytes) {
    reading_ = false;
    if (input_ended_) {
        if (closing_ && !writing_) {
            finish();
        }
        return; // close() cancelled the read
    }
    if (bytes > 0) {
        decoder_.feed(std::string_view{buffer_.data(), bytes});
        try {
            while (auto body = decoder_.next()) {
                on_message_(*body);
                if (input_ended_) {
                    return; // the message closed the connection (LSP `exit`)
                }
            }
        } catch (const core::ProtocolError& e) {
            log_.log(core::LogLevel::error, e.what());
            protocol_failed_ = true;
            end_input();
            return;
        }
    }
    if (error || bytes == 0) {
        if (error && error != asio::error::eof && error != asio::error::broken_pipe) {
            log_.log(core::LogLevel::warn, "input read failed: " + error.message());
        }
        if (decoder_.has_partial()) {
            log_.log(core::LogLevel::warn, "input ended inside a message; the fragment is dropped");
        }
        end_input();
        return;
    }
    read_next();
}

void StreamConnection::end_input() {
    if (input_ended_) {
        return;
    }
    input_ended_ = true;
    if (output_) {
        std::error_code ignored;
        input_.close(ignored); // cancels a pending read; the descriptor is ours to drop
    }
    if (on_input_end_) {
        on_input_end_();
    }
}

void StreamConnection::send(std::string body) {
    asio::post(io_, [this, body = std::move(body)]() mutable {
        if (finished_) {
            log_.log(core::LogLevel::debug, "dropped a message sent after close");
            return;
        }
        writes_.push_back(encode_frame(decoder_.framing(), body));
        if (!writing_) {
            write_next();
        }
    });
}

void StreamConnection::close() {
    asio::post(io_, [this] {
        closing_ = true;
        if (!input_ended_) {
            input_ended_ = true;
            if (output_) {
                std::error_code ignored;
                input_.close(ignored);
            } // duplex: a pending read ends when finish() closes the stream
        }
        if (!writing_) {
            finish();
        }
    });
}

void StreamConnection::write_next() {
    if (writes_.empty()) {
        writing_ = false;
        if (closing_) {
            finish();
        }
        return;
    }
    writing_ = true;
    asio::async_write(output(), asio::buffer(writes_.front()),
                      [this](const std::error_code& error, std::size_t /*bytes*/) {
                          writes_.pop_front();
                          if (error) {
                              // The reader is gone; nothing queued can reach it.
                              log_.log(core::LogLevel::warn,
                                       "output write failed: " + error.message());
                              writes_.clear();
                              writing_ = false;
                              closing_ = true;
                              end_input();
                              finish();
                              return;
                          }
                          write_next();
                      });
}

void StreamConnection::finish() {
    if (finished_) {
        return;
    }
    std::error_code ignored;
    output().close(ignored);
    if (reading_) {
        // The cancelled operation still owns a reference to buffer_. The
        // close callback may destroy this connection once that read completes.
        return;
    }
    finished_ = true;
    guard_.reset();
    if (auto on_closed = std::move(on_closed_)) {
        on_closed();
    }
}

} // namespace ulsp::transport
