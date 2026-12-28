#include "transport/stream_connection.hpp"

#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/post.hpp>
#include <asio/write.hpp>

#include <exception>
#include <system_error>
#include <utility>

namespace ulsp::transport {
namespace {

/// Whether the other side closed the stream. Each agent and editor that is closed while something
/// is on its way to it leaves like this: nobody has to do anything about it.
bool peer_left(const std::error_code& error) {
#if defined(_WIN32)
    if (error.category() == asio::error::get_system_category() &&
        error.value() == ERROR_NO_DATA) { // a pipe whose client is gone
        return true;
    }
#endif
    return error == asio::error::eof || error == asio::error::broken_pipe ||
           error == asio::error::connection_reset;
}

} // namespace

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
    if (error && !peer_left(error)) {
        log_.log(core::LogLevel::warn, "input read failed: " + error.message());
    }
    read_all_ = error || bytes == 0;
    take_messages({buffer_.data(), bytes});
}

bool StreamConnection::held() const {
    return unsent_ > max_unsent || (full_ && full_());
}

/// Hands on what the decoder holds, with what was just read, then reads on; or stops
/// in between.
void StreamConnection::take_messages(std::string_view read) {
    // The I/O thread is every session's: one that sends thousands at a time lets the
    // others in between.
    constexpr int per_turn = 64;
    paused_ = false;
    try {
        decoder_.feed(read);
        for (int taken = 0;; ++taken) {
            if (held()) {
                paused_ = true;
                return;
            }
            if (taken == per_turn) {
                next_turn();
                return;
            }
            const auto body = decoder_.next();
            if (!body) {
                break;
            }
            on_message_(*body);
            if (input_ended_) {
                return; // the message closed the connection (LSP `exit`)
            }
        }
    } catch (const std::exception& e) { // of any kind: nobody reads on after it
        log_.log(core::LogLevel::error, e.what());
        protocol_failed_ = true;
        end_input();
        return;
    }
    if (!read_all_) {
        read_next();
        return;
    }
    if (decoder_.has_partial()) {
        log_.log(core::LogLevel::warn, "input ended inside a message; the fragment is dropped");
    }
    end_input();
}

/// Takes the rest after what waits on this thread. Until then it counts as a read under
/// way: the connection does not finish, and with that perhaps go, before it.
void StreamConnection::next_turn() {
    reading_ = true;
    asio::post(io_, [this] {
        reading_ = false;
        if (!input_ended_) {
            take_messages({});
        } else if (closing_ && !writing_) {
            finish();
        }
    });
}

void StreamConnection::take_on() {
    if (paused_ && !input_ended_ && !held()) {
        take_messages({});
    }
}

void StreamConnection::resume() {
    asio::post(io_, [this] { take_on(); });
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
    unsent_ += body.size(); // now: a message may be answered before this thread's next turn
    asio::post(io_, [this, body = std::move(body)]() mutable {
        if (finished_) {
            log_.log(core::LogLevel::debug, "dropped a message sent after close");
            return;
        }
        writes_.push_back({encode_frame(decoder_.framing(), body), body.size()});
        if (!writing_) {
            write_next();
        }
    });
}

void StreamConnection::close(std::string last) {
    asio::post(io_, [this, last = std::move(last)]() mutable {
        if (closing_) {
            return;
        }
        closing_ = true;
        last_ = std::move(last);
        if (!input_ended_) {
            input_ended_ = true;
            if (output_) {
                std::error_code ignored;
                input_.close(ignored);
            } // duplex: a pending read ends when finish() closes the stream
        }
        if (!writing_) {
            write_next();
        }
    });
}

void StreamConnection::abort() {
    asio::post(io_, [this] {
        closing_ = true;
        input_ended_ = true;
        if (output_) {
            std::error_code ignored;
            input_.close(ignored);
        }
        finish();
    });
}

void StreamConnection::write_next() {
    if (writes_.empty() && !last_.empty()) {
        writes_.push_back({std::exchange(last_, {}), 0});
    }
    if (writes_.empty()) {
        writing_ = false;
        if (closing_) {
            finish();
        }
        return;
    }
    writing_ = true;
    asio::async_write(output(), asio::buffer(writes_.front().frame),
                      [this](const std::error_code& error, std::size_t /*bytes*/) {
                          unsent_ -= writes_.front().body;
                          writes_.pop_front();
                          if (error) {
                              // The reader is gone; nothing queued can reach it.
                              log_.log(peer_left(error) ? core::LogLevel::debug
                                                        : core::LogLevel::warn,
                                       "output write failed: " + error.message());
                              writes_.clear();
                              last_.clear();
                              writing_ = false;
                              closing_ = true;
                              end_input();
                              finish();
                              return;
                          }
                          take_on(); // first: the last write may end with this destroyed
                          write_next();
                      });
}

void StreamConnection::finish() {
    if (finished_) {
        return;
    }
    std::error_code ignored;
    output().close(ignored);
    if (reading_ || writing_) {
        // The cancelled operation still owns a reference to its buffer. The
        // close callback may destroy this connection once it completes.
        return;
    }
    finished_ = true;
    guard_.reset();
    if (auto on_closed = std::move(on_closed_)) {
        on_closed();
    }
}

} // namespace ulsp::transport
