#include "daemon/sessions.hpp"

#include "engine/core/error.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/rpc/dispatcher.hpp"

#include <asio/executor_work_guard.hpp>
#include <asio/post.hpp>

#include <algorithm>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::daemon {

struct Sessions::Connection {
    Connection(asio::io_context& io, ClientKind client, std::string key)
        : kind(client), queue(std::move(key)), alive(asio::make_work_guard(io)) {}

    /// As runner mode exits (runner.cpp); "" when the session does not.
    std::string ending() const {
        if (stream->protocol_failed()) {
            return encode_ending(1);
        }
        return goes_on ? std::string() : encode_ending(dispatcher->lifecycle().exit_code());
    }

    std::unique_ptr<transport::StreamConnection> stream;
    std::unique_ptr<rpc::Dispatcher> dispatcher;
    std::unique_ptr<runner::FrontEnd> front_end;
    ClientKind kind;
    /// Its workspace's, in the pool: on a disk that does not answer, sessions that end
    /// hold no more workers than the requests on it may.
    std::string queue;
    /// Keeps the loop until the connection is removed: its stream may close
    /// long before what it asked for is done.
    asio::executor_work_guard<asio::io_context::executor_type> alive;
    bool waiting = false; // for its dispatcher to be idle, and from then on once closed
    bool closed = false;  // its stream did
    bool goes_on = false; // at the next daemon
};

Sessions::Sessions(asio::io_context& io, core::Logger& log, std::function<void()> gone)
    : io_(io), log_(log), gone_(std::move(gone)) {}

Sessions::~Sessions() = default;

void Sessions::open(transport::NativeStream stream, ClientKind client,
                    const session::FrontEndContext& context) {
    const auto protocol = client == ClientKind::lsp ? rpc::Protocol::lsp : rpc::Protocol::mcp;
    if (!pool_) {
        pool_.emplace(core::default_thread_count());
    }
    auto made = std::make_unique<Connection>(io_, client, session::queue_of(context.cwd));
    Connection& conn = *made;
    conn.stream = std::make_unique<transport::StreamConnection>(
        io_, std::move(stream),
        protocol == rpc::Protocol::lsp ? transport::Framing::content_length
                                       : transport::Framing::newline,
        log_);
    conn.dispatcher = std::make_unique<rpc::Dispatcher>(
        protocol, *pool_, [&conn](std::string body) { conn.stream->send(std::move(body)); }, log_);
    conn.front_end = session::make_front_end(*conn.dispatcher, context);
    conn.dispatcher->on_exit([&conn] { conn.stream->close(conn.ending()); });
    conn.stream->hold_while([&conn] { return conn.dispatcher->full(); });
    conn.dispatcher->on_room([&conn] { conn.stream->resume(); });
    const std::uint64_t id = next_id_++;
    connections_.emplace(id, std::move(made));
    conn.stream->start([&conn](std::string_view body) { conn.dispatcher->receive(body); },
                       [this, id] { close_when_idle(id); },
                       [this, id] { asio::post(io_, [this, id] { on_closed(id); }); });
}

void Sessions::close_all(Parting parting) {
    if (parting == Parting::goes_on) {
        leave_mcp_to_the_next();
    }
    for (const auto& [id, conn] : connections_) {
        close_when_idle(id);
    }
}

void Sessions::leave_mcp_to_the_next() {
    for (const auto& [id, conn] : connections_) {
        if (conn->kind == ClientKind::mcp) {
            conn->goes_on = true;
            close_when_idle(id);
        }
    }
}

void Sessions::abort_all() {
    for (const auto& [id, conn] : connections_) {
        conn->dispatcher->cancel_all();
        conn->stream->abort();
    }
}

std::size_t Sessions::count(ClientKind client) const {
    return static_cast<std::size_t>(std::ranges::count_if(
        connections_, [client](const auto& c) { return c.second->kind == client; }));
}

void Sessions::release_free_heaps() {
    if (pool_) {
        pool_->release_free_heaps();
    }
}

void Sessions::close_when_idle(std::uint64_t id) {
    Connection& conn = *connections_.at(id);
    if (conn.waiting) {
        return;
    }
    conn.waiting = true;
    conn.dispatcher->when_idle([this, id] { asio::post(io_, [this, id] { on_idle(id); }); });
}

void Sessions::on_idle(std::uint64_t id) {
    Connection& conn = *connections_.at(id);
    if (!conn.closed) {
        conn.waiting = false;
        conn.stream->close(conn.ending());
        return;
    }
    if (!pool_) {
        throw core::InvariantError("daemon::Sessions::on_idle", "a session has no worker threads",
                                   "keep the pool until the last session is gone (remove)");
    }
    pool_->submit(conn.queue, std::nullopt, [this, id, &conn](const std::stop_token& /*stop*/) {
        conn.front_end.reset();
        asio::post(io_, [this, id] { remove(id); });
    });
}

void Sessions::on_closed(std::uint64_t id) {
    Connection& conn = *connections_.at(id);
    conn.closed = true;
    conn.dispatcher->cancel_all();
    close_when_idle(id);
}

void Sessions::remove(std::uint64_t id) {
    std::unique_ptr<Connection> conn = std::move(connections_.at(id));
    connections_.erase(id);
    conn->dispatcher.reset();
    asio::post(io_, [conn = std::move(conn)] {}); // what was sent to its stream runs first
    if (connections_.empty()) {
        pool_.reset(); // no dispatcher is left to use it: join its threads
    }
    gone_();
}

} // namespace ulsp::daemon
