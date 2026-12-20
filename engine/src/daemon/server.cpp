#include "daemon/server.hpp"

#include "daemon/control_response.hpp"
#include "daemon/spawn.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/crash/crash.hpp"
#include "engine/daemon/footprint.hpp"
#include "engine/daemon/socket_activation.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/session/front_end.hpp"
#include "engine/session/session.hpp"
#include "engine/version.h"
#include "transport/stream_connection.hpp"

#include <asio/post.hpp>
#include <asio/read_until.hpp>
#include <asio/signal_set.hpp>
#include <asio/steady_timer.hpp>
#include <asio/streambuf.hpp>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <istream>
#include <map>
#include <optional>
#include <source_location>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::daemon {

namespace {

using transport::NativeStream;

/// Where installed plugins live. The install command writes the same path
/// under the shared cache base; no network is involved in loading it.
session::RegistryOptions with_plugin_store(session::RegistryOptions options,
                                           const std::filesystem::path& cache_base) {
    if (options.plugin_store.empty()) {
        options.plugin_store = cache_base / "plugins";
    }
    if (options.plugin_load.official_grammars.empty()) {
        for (const analysis::Grammar& grammar : analysis::grammars()) {
            options.plugin_load.official_grammars.emplace_back(grammar.id);
        }
    }
    return options;
}

class Server {
public:
    Server(DaemonConfig config, FileLock instance, core::Logger& log, const core::Clock& clock)
        : config_(std::move(config)), log_(log), instance_(std::move(instance)),
          process_{"daemon", process_id(), clock.now(), &clock},
          registry_(with_plugin_store(config_.registry, config_.cache_base)),
          listener_(io_, config_.paths.socket, config_.inherited_socket), maintenance_(io_),
          idle_timer_(io_), signals_(io_, SIGTERM, SIGINT) {}

    ~Server() = default;
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    Server(Server&&) = delete;
    Server& operator=(Server&&) = delete;

    int run() {
        listener_.start([this](NativeStream stream) { handshake(std::move(stream)); });
        signals_.async_wait([this](const std::error_code& error, int signal) {
            if (!error) {
                info("signal " + std::to_string(signal) + ": draining");
                drain(true);
            }
        });
        info(std::string(config_.inherited_socket ? "serving the activated socket "
                                                  : "listening on ") +
             config_.paths.socket.string() + " (pid " + std::to_string(process_.pid) +
             ", version " + std::string(version_string()) + ")");
        tell_manager("READY=1");
        sweep_caches();
        review();
        io_.run();
        info("drained; checkpointing and exiting");
        return 0;
    }

private:
    struct Connection {
        std::unique_ptr<transport::StreamConnection> stream;
        std::unique_ptr<rpc::Dispatcher> dispatcher;
        std::unique_ptr<runner::FrontEnd> front_end;
        ClientKind kind = ClientKind::mcp;
        bool closing = false;
    };

    struct Pending {
        NativeStream stream;
        asio::streambuf buffer{max_handshake_line};

        explicit Pending(NativeStream accepted) : stream(std::move(accepted)) {
            // An entire message-mode pipe write can arrive at once.
            (void)buffer.prepare(max_handshake_line);
        }
    };

    void info(const std::string& message,
              std::source_location at = std::source_location::current()) {
        log_.log(core::LogLevel::info, message, {}, at);
    }

    /// systemd's notify protocol; a no-op without a service manager.
    void tell_manager(std::string_view state) {
        if (!notify_service(state)) {
            log_.log(core::LogLevel::warn,
                     "could not tell the service manager '" + std::string(state) + "'");
        }
    }

    /// The cache sweep (engine/cache/sweep.hpp): at start, then at most once a
    /// day, on a session arriving — an event, never a timer of its own, so the
    /// daemon at rest still has nothing to wake for. It runs on a thread of its
    /// own, never on the I/O thread: the daemon is listening before it starts,
    /// and no handshake waits for it however many caches it deletes.
    void sweep_caches() {
        next_sweep_ = process_.clock->now() + cache::sweep_interval;
        if (sweeper_.joinable()) {
            sweeper_.join(); // the previous one, a day old
        }
        sweeping_ = true;
        sweeper_ = std::jthread([this] {
            const crash::ThreadScope thread("cache sweep");
            sweep_now();
            sweeping_ = false;
        });
    }

    void sweep_now() {
        try {
            cache::SweepPolicy policy;
            policy.ttl = config_.cache_ttl;
            policy.now = process_.clock->wall_now();
            const auto report = cache::sweep_if_due(config_.cache_base, policy);
            if (!report) {
                return;
            }
            for (const auto& warning : report->warnings) {
                log_.log(core::LogLevel::warn, "cache sweep: " + warning);
            }
            for (const auto& e : report->entries) {
                if (e.removed) {
                    info("cache sweep: removed " + e.dir.string() + " (" + e.reason + ")");
                }
            }
            info("cache sweep: removed " + std::to_string(report->removed) + " caches, " +
                 std::to_string(report->freed) + " bytes");
        } catch (const core::Error& e) {
            log_.log(core::LogLevel::warn, std::string("cache sweep failed: ") + e.what());
        }
    }

    static std::string take_line(asio::streambuf& buffer) {
        std::istream in(&buffer);
        std::string line;
        std::getline(in, line);
        return line;
    }

    void handshake(NativeStream stream) {
        auto pending = std::make_shared<Pending>(std::move(stream));
        handshakes_.push_back(pending);
        std::erase_if(handshakes_, [](const auto& weak) { return weak.expired(); });
        asio::async_read_until(pending->stream, pending->buffer, '\n',
                               [this, pending](const std::error_code& error, std::size_t) {
                                   if (!error) {
                                       on_hello(pending, take_line(pending->buffer));
                                   }
                               });
    }

    void reply(NativeStream& stream, bool ok) {
        // A short line to a fresh local socket: written synchronously.
        write_all(stream.native_handle(),
                  encode(Reply{ok, std::string(version_string()), process_.pid}));
    }

    void on_hello(const std::shared_ptr<Pending>& pending, const std::string& line) {
        auto hello = parse_hello(line);
        if (!hello) {
            log_.log(core::LogLevel::warn, hello.error().what());
            return; // closing the descriptor tells the client
        }
        if (hello.value().kind == ClientKind::control) {
            reply(pending->stream, true);
            asio::async_read_until(pending->stream, pending->buffer, '\n',
                                   [this, pending](const std::error_code& error, std::size_t) {
                                       if (!error) {
                                           control(pending, take_line(pending->buffer));
                                       }
                                   });
            return;
        }
        if (hello.value().version != version_string()) {
            info("client of version " + hello.value().version + " connected: handing off");
            auto stream = std::move(pending->stream); // finish() only closes pending streams
            drain(false); // withdraw and release first, so the client can spawn its own
            reply(stream, false);
            return;
        }
        if (draining_ || pending->buffer.size() != 0) {
            return; // draining, or bytes before our reply: closing tells the client
        }
        reply(pending->stream, true);
        open(*pending, hello.value());
    }

    void control(const std::shared_ptr<Pending>& pending, const std::string& command) {
        constexpr auto response_timeout = std::chrono::seconds(5);
        if (command == "status") {
            detail::send_control_response(std::move(pending->stream),
                                          session::render_status(registry_, process_),
                                          response_timeout);
        } else if (command == "stats") {
            detail::send_control_response(std::move(pending->stream), stats(), response_timeout);
        } else if (command == "stop") {
            write_all(pending->stream.native_handle(), "draining\n");
            drain(true);
        } else {
            detail::send_control_response(
                std::move(pending->stream),
                "unknown command '" + command + "' (status, stats, stop)\n", response_timeout);
        }
    }

    void open(Pending& pending, const Hello& hello) {
        const auto protocol =
            hello.kind == ClientKind::lsp ? rpc::Protocol::lsp : rpc::Protocol::mcp;
        const std::uint64_t id = next_id_++;
        auto conn = std::make_unique<Connection>();
        conn->kind = hello.kind;
        conn->stream = std::make_unique<transport::StreamConnection>(
            io_, std::move(pending.stream),
            protocol == rpc::Protocol::lsp ? transport::Framing::content_length
                                           : transport::Framing::newline,
            log_);
        auto* stream = conn->stream.get();
        if (!pool_) {
            pool_.emplace(core::default_thread_count()); // the first session's
        }
        conn->dispatcher = std::make_unique<rpc::Dispatcher>(
            protocol, *pool_, [stream](std::string body) { stream->send(std::move(body)); }, log_);
        auto* dispatcher = conn->dispatcher.get();
        conn->front_end = session::make_front_end(
            *dispatcher, session::FrontEndContext{&registry_, &process_, hello.cwd});
        dispatcher->on_exit([stream] { stream->close(); });
        stream->start([dispatcher](std::string_view body) { dispatcher->receive(body); },
                      [this, id] { close_when_idle(id); },
                      [this, id] { asio::post(io_, [this, id] { remove(id); }); });
        connections_.emplace(id, std::move(conn));
        if (process_.clock->now() >= next_sweep_) {
            sweep_caches();
        }
        review();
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
        if (connections_.empty()) {
            pool_.reset(); // no dispatcher is left to use it: join its threads
            if (draining_) {
                finish();
                return;
            }
        }
        review();
    }

    void drain(bool close_sessions) {
        if (!draining_) {
            draining_ = true;
            tell_manager("STOPPING=1");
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
        maintenance_.cancel();
        idle_timer_.cancel();
        signals_.cancel(ignored);
        for (const auto& weak : handshakes_) {
            if (const auto pending = weak.lock()) {
                pending->stream.close(ignored); // a client that never said hello
            }
        }
    }

    /// After anything that may change whether the daemon is at rest: exactly
    /// one of the maintenance timer (something to look after) or the idle
    /// deadline (nothing: exit after `idle_exit`, never when 0) is armed.
    void review() {
        if (draining_) {
            return;
        }
        if (!connections_.empty() || !registry_.idle()) {
            at_rest_ = false;
            idle_timer_.cancel();
            if (!maintaining_) {
                maintaining_ = true;
                maintain();
            }
            return;
        }
        if (at_rest_) {
            return;
        }
        at_rest_ = true;
        if (!sweeping_ && sweeper_.joinable()) {
            sweeper_.join(); // finished: hand its stack back too
        }
        // Pools and indexes just went, and nothing parses until a session
        // comes: drop the compiled queries too, then hand the heap back.
        session::drop_queries(config_.registry.host);
        release_memory();
        info("at rest: no session, nothing loaded");
        if (config_.idle_exit.count() == 0) {
            return;
        }
        idle_timer_.expires_after(config_.idle_exit);
        idle_timer_.async_wait([this](const std::error_code& error) {
            if (!error && at_rest_) { // a session may have arrived after it fired
                info("idle for " + std::to_string(config_.idle_exit.count()) + " ms: exiting");
                drain(true);
            }
        });
    }

    void maintain() {
        maintenance_.expires_after(config_.maintenance);
        maintenance_.async_wait([this](const std::error_code& error) {
            maintaining_ = false;
            if (error) {
                return;
            }
            registry_.tick(); // evictions start here; their threads are joined next time
            if (const auto unloads = registry_.unloads(); unloads != unloads_seen_) {
                unloads_seen_ = unloads;
                if (pool_) {
                    pool_->release_free_heaps(); // sessions stay, the workspace's memory must not
                }
            }
            review();
        });
    }

    std::string stats() const {
        const auto hosts = registry_.hosts();
        const auto loaded = std::ranges::count_if(hosts, [](const auto& h) { return h->loaded(); });
        std::string out = "status: ok\npid: " + std::to_string(process_.pid) + "\n";
        if (const auto f = read_footprint("/proc/self")) {
            out += "threads: " + std::to_string(f->threads) + "\n";
            out += "anon_rss: " + std::to_string(f->anon_rss) + "\n";
            out += "mapped_rss: " + std::to_string(f->mapped_rss) + "\n";
            out += "context_switches: " + std::to_string(f->context_switches) + "\n";
        }
        out += "interactive_threads: " + std::to_string(pool_ ? pool_->size() : 0) + "\n";
        out += "sessions: " + std::to_string(connections_.size()) + "\n";
        const auto lsp = std::ranges::count_if(
            connections_, [](const auto& c) { return c.second->kind == ClientKind::lsp; });
        out += "lsp_clients: " + std::to_string(lsp) + "\n";
        out += "mcp_clients: " + std::to_string(std::ssize(connections_) - lsp) + "\n";
        out += "workspaces: " + std::to_string(hosts.size()) + "\n";
        out += "workspaces_loaded: " + std::to_string(loaded) + "\n";
        out += "at_rest: " + std::string(at_rest_ ? "true" : "false") + "\n";
        out += "idle_exit_ms: " + std::to_string(config_.idle_exit.count()) + "\n";
        out +=
            "socket_activated: " + std::string(config_.inherited_socket ? "true" : "false") + "\n";
        return out;
    }

    DaemonConfig config_;
    core::Logger& log_;
    std::optional<FileLock> instance_;
    session::ProcessInfo process_;
    std::optional<core::InteractivePool> pool_; // while any session is connected
    session::WorkspaceRegistry registry_;
    asio::io_context io_;
    Listener listener_;
    asio::steady_timer maintenance_;
    asio::steady_timer idle_timer_;
    asio::signal_set signals_;
    std::map<std::uint64_t, std::unique_ptr<Connection>> connections_;
    std::vector<std::weak_ptr<Pending>> handshakes_;
    std::uint64_t next_id_ = 0;
    std::uint64_t unloads_seen_ = 0;
    std::chrono::steady_clock::time_point next_sweep_;
    bool draining_ = false;
    bool maintaining_ = false;
    bool at_rest_ = false;
    std::atomic<bool> sweeping_{false};
    std::jthread sweeper_; // last: joined before anything it reads dies
};

} // namespace

int serve_daemon(DaemonConfig config, FileLock instance, core::Logger& log,
                 const core::Clock& clock) {
#if !defined(_WIN32)
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR || std::signal(SIGHUP, SIG_IGN) == SIG_ERR) {
        throw core::IoError("daemon", "cannot ignore SIGPIPE / SIGHUP", "report the platform");
    }
#endif
    Server server(std::move(config), std::move(instance), log, clock);
    return server.run();
}

} // namespace ulsp::daemon
