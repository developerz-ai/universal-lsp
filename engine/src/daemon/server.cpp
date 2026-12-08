#include "daemon/server.hpp"

#include "engine/core/thread_pool.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/session/front_end.hpp"
#include "engine/session/session.hpp"
#include "engine/version.h"
#include "transport/stream_connection.hpp"

#include <asio/posix/stream_descriptor.hpp>
#include <asio/post.hpp>
#include <asio/read_until.hpp>
#include <asio/signal_set.hpp>
#include <asio/steady_timer.hpp>
#include <asio/streambuf.hpp>
#include <unistd.h>

#include <csignal>
#include <istream>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::daemon {
namespace {

using transport::NativeStream;

class Server {
public:
    Server(DaemonConfig config, FileLock instance, core::Logger& log, const core::Clock& clock)
        : config_(std::move(config)), log_(log), clock_(clock), instance_(std::move(instance)),
          process_{"daemon", ::getpid(), clock.now(), &clock}, pool_(core::default_thread_count()),
          registry_(config_.registry), janitor_(registry_, config_.maintenance),
          listener_(io_, config_.paths.socket), timer_(io_), signals_(io_, SIGTERM, SIGINT) {}

    ~Server() = default;
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    Server(Server&&) = delete;
    Server& operator=(Server&&) = delete;

    int run() {
        listener_.start([this](int fd) { handshake(fd); });
        signals_.async_wait([this](const std::error_code& error, int signal) {
            if (!error) {
                info("signal " + std::to_string(signal) + ": draining");
                drain(true);
            }
        });
        arm_timer();
        info("listening on " + config_.paths.socket.string() + " (pid " +
             std::to_string(process_.pid) + ", version " + std::string(version_string()) + ")");
        io_.run();
        info("drained; checkpointing and exiting");
        return 0;
    }

private:
    struct Connection {
        std::unique_ptr<transport::StreamConnection> stream;
        std::unique_ptr<rpc::Dispatcher> dispatcher;
        std::unique_ptr<runner::FrontEnd> front_end;
        bool closing = false;
    };

    struct Pending {
        asio::posix::stream_descriptor stream;
        asio::streambuf buffer{max_handshake_line};

        Pending(asio::io_context& io, int fd) : stream(io, fd) {}
    };

    void info(const std::string& message) { log_.log(core::LogLevel::info, message); }

    static std::string take_line(asio::streambuf& buffer) {
        std::istream in(&buffer);
        std::string line;
        std::getline(in, line);
        return line;
    }

    void handshake(int fd) {
        auto pending = std::make_shared<Pending>(io_, fd);
        handshakes_.push_back(pending);
        std::erase_if(handshakes_, [](const auto& weak) { return weak.expired(); });
        asio::async_read_until(pending->stream, pending->buffer, '\n',
                               [this, pending](const std::error_code& error, std::size_t) {
                                   if (!error) {
                                       on_hello(pending, take_line(pending->buffer));
                                   }
                               });
    }

    void reply(Pending& pending, bool ok) {
        // A short line to a fresh local socket: written synchronously.
        write_all(pending.stream.native_handle(),
                  encode(Reply{ok, std::string(version_string()), process_.pid}));
    }

    void on_hello(const std::shared_ptr<Pending>& pending, const std::string& line) {
        auto hello = parse_hello(line);
        if (!hello) {
            log_.log(core::LogLevel::warn, hello.error().what());
            return; // closing the descriptor tells the client
        }
        if (hello.value().kind == ClientKind::control) {
            reply(*pending, true);
            asio::async_read_until(pending->stream, pending->buffer, '\n',
                                   [this, pending](const std::error_code& error, std::size_t) {
                                       if (!error) {
                                           control(*pending, take_line(pending->buffer));
                                       }
                                   });
            return;
        }
        if (hello.value().version != version_string()) {
            info("client of version " + hello.value().version + " connected: handing off");
            drain(false); // unlink and release first, so the client can spawn its own
            reply(*pending, false);
            return;
        }
        if (draining_ || pending->buffer.size() != 0) {
            return; // draining, or bytes before our reply: closing tells the client
        }
        reply(*pending, true);
        open(*pending, hello.value());
    }

    void control(Pending& pending, const std::string& command) {
        const int fd = pending.stream.native_handle();
        if (command == "status") {
            write_all(fd, session::render_status(registry_, process_));
        } else if (command == "stop") {
            write_all(fd, "draining\n");
            drain(true);
        } else {
            write_all(fd, "unknown command '" + command + "' (status, stop)\n");
        }
    }

    void open(Pending& pending, const Hello& hello) {
        const int fd = pending.stream.release();
        const int out = ::dup(fd);
        if (out < 0) {
            ::close(fd);
            log_.log(core::LogLevel::error, "dup failed: out of descriptors; connection dropped");
            return;
        }
        const auto protocol =
            hello.kind == ClientKind::lsp ? rpc::Protocol::lsp : rpc::Protocol::mcp;
        const std::uint64_t id = next_id_++;
        auto conn = std::make_unique<Connection>();
        conn->stream = std::make_unique<transport::StreamConnection>(
            io_, NativeStream(io_, fd), NativeStream(io_, out),
            protocol == rpc::Protocol::lsp ? transport::Framing::content_length
                                           : transport::Framing::newline,
            log_);
        auto* stream = conn->stream.get();
        conn->dispatcher = std::make_unique<rpc::Dispatcher>(
            protocol, pool_, [stream](std::string body) { stream->send(std::move(body)); }, log_);
        auto* dispatcher = conn->dispatcher.get();
        conn->front_end = session::make_front_end(
            *dispatcher, session::FrontEndContext{&registry_, &process_, hello.cwd});
        dispatcher->on_exit([stream] { stream->close(); });
        stream->start([dispatcher](std::string_view body) { dispatcher->receive(body); },
                      [this, id] { close_when_idle(id); },
                      [this, id] { asio::post(io_, [this, id] { remove(id); }); });
        connections_.emplace(id, std::move(conn));
        idle_since_.reset();
    }

    /// Answers what is in flight, then closes. Once per connection.
    void close_when_idle(std::uint64_t id) {
        const auto it = connections_.find(id);
        if (it == connections_.end() || it->second->closing) {
            return;
        }
        it->second->closing = true;
        auto* stream = it->second->stream.get();
        it->second->dispatcher->when_idle([stream] { stream->close(); });
    }

    void remove(std::uint64_t id) {
        const auto it = connections_.find(id);
        if (it == connections_.end()) {
            return;
        }
        std::unique_ptr<Connection> conn = std::move(it->second);
        connections_.erase(it);
        conn->front_end.reset(); // drains: sends posted from here run before the stream dies
        conn->dispatcher.reset();
        asio::post(io_, [conn = std::move(conn)] {});
        if (draining_ && connections_.empty()) {
            finish();
        }
    }

    void drain(bool close_sessions) {
        if (!draining_) {
            draining_ = true;
            listener_.close();
            instance_.reset(); // a successor may start now; cache writer locks stay ours
        }
        if (close_sessions) {
            std::vector<std::uint64_t> ids;
            ids.reserve(connections_.size());
            for (const auto& [id, conn] : connections_) {
                ids.push_back(id);
            }
            for (const auto id : ids) {
                close_when_idle(id);
            }
        }
        if (connections_.empty()) {
            finish();
        }
    }

    void finish() {
        std::error_code ignored;
        timer_.cancel();
        signals_.cancel(ignored);
        for (const auto& weak : handshakes_) {
            if (const auto pending = weak.lock()) {
                pending->stream.close(ignored); // a client that never said hello
            }
        }
    }

    void arm_timer() {
        timer_.expires_after(config_.maintenance);
        timer_.async_wait([this](const std::error_code& error) {
            if (error) {
                return;
            }
            if (connections_.empty() && registry_.idle()) {
                const auto now = clock_.now();
                if (!idle_since_) {
                    idle_since_ = now;
                } else if (now - *idle_since_ >= config_.idle_exit) {
                    info("idle: no session and nothing loaded; exiting");
                    drain(true);
                    return;
                }
            } else {
                idle_since_.reset();
            }
            arm_timer();
        });
    }

    DaemonConfig config_;
    core::Logger& log_;
    const core::Clock& clock_;
    std::optional<FileLock> instance_;
    session::ProcessInfo process_;
    core::InteractivePool pool_;
    session::WorkspaceRegistry registry_;
    session::RegistryJanitor janitor_;
    asio::io_context io_;
    Listener listener_;
    asio::steady_timer timer_;
    asio::signal_set signals_;
    std::map<std::uint64_t, std::unique_ptr<Connection>> connections_;
    std::vector<std::weak_ptr<Pending>> handshakes_;
    std::uint64_t next_id_ = 0;
    bool draining_ = false;
    std::optional<std::chrono::steady_clock::time_point> idle_since_;
};

} // namespace

int serve_daemon(DaemonConfig config, FileLock instance, core::Logger& log,
                 const core::Clock& clock) {
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR || std::signal(SIGHUP, SIG_IGN) == SIG_ERR) {
        throw core::IoError("daemon", "cannot ignore SIGPIPE / SIGHUP", "report the platform");
    }
    Server server(std::move(config), std::move(instance), log, clock);
    return server.run();
}

} // namespace ulsp::daemon
