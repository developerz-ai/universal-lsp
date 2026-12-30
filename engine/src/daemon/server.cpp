#include "daemon/server.hpp"

#include "daemon/cache_sweeper.hpp"
#include "daemon/control_response.hpp"
#include "daemon/descriptor_limit.hpp"
#include "daemon/event_loop.hpp"
#include "daemon/sessions.hpp"
#include "daemon/spawn.hpp"
#include "daemon/status.hpp"
#include "engine/core/error.hpp"
#include "engine/crash/crash.hpp"
#include "engine/daemon/footprint.hpp"
#include "engine/daemon/socket_activation.hpp"
#include "engine/rpc/json.hpp"
#include "engine/session/front_end.hpp"
#include "engine/session/session.hpp"
#include "engine/version.h"

#include <asio/executor_work_guard.hpp>
#include <asio/post.hpp>
#include <asio/read_until.hpp>
#include <asio/signal_set.hpp>
#include <asio/steady_timer.hpp>
#include <asio/streambuf.hpp>

#include <algorithm>
#include <csignal>
#include <exception>
#include <future>
#include <istream>
#include <optional>
#include <source_location>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::daemon {

namespace {

using detail::Stats;
using transport::NativeStream;

class Server {
public:
    Server(DaemonConfig config, std::optional<core::FileLock> instance, core::Logger& log,
           const core::Clock& clock)
        : config_(std::move(config)), log_(log), instance_(std::move(instance)),
          process_{"daemon", process_id(), clock.now(), &clock}, registry_(config_.registry),
          listener_(io_, config_.paths.socket, config_.inherited_socket), maintenance_(io_),
          idle_timer_(io_), drain_deadline_(io_), signals_(io_, SIGTERM, SIGINT),
          sessions_(io_, log, [this] { session_gone(); }),
          sweeper_(config_.cache_base, config_.cache_ttl, log, clock) {}

    ~Server() = default;
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    Server(Server&&) = delete;
    Server& operator=(Server&&) = delete;

    int run() {
        listener_.start([this](NativeStream stream) { handshake(std::move(stream)); });
        await_signal();
        info(std::string(config_.inherited_socket ? "serving the activated socket "
                                                  : "listening on ") +
             config_.paths.socket.string() + " (pid " + std::to_string(process_.pid) +
             ", version " + std::string(version_string()) + ")");
        tell_manager("READY=1");
        sweeper_.sweep_if_due();
        review();
        detail::run_handlers(io_, log_);
        info("drained; exiting");
        return 0;
    }

private:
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

    void await_signal() {
        signals_.async_wait([this](const std::error_code& error, int signal) {
            if (error) {
                return;
            }
            await_signal(); // first: another one is what cuts the drain short
            info("signal " + std::to_string(signal) + ": draining");
            drain(Parting::goes_on); // a restart, or an upgrade: agents work through it
        });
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
        const bool other_version =
            hello.value().version != version_string() && !hello.value().resumes;
        if (other_version && config_.inherited_socket &&
            process_.clock->now() - process_.started < activated_rest) {
            reply(pending->stream, false);
            info("client of version " + hello.value().version +
                 " refused: this daemon was just started, and its manager would start the same");
            return;
        }
        if (other_version) {
            auto stream = std::move(pending->stream); // finish() only closes pending streams
            const bool begins = !draining_;
            drain(Parting::stays); // withdraw and release first, so the client can spawn its own
            reply(stream, false);
            info("client of version " + hello.value().version + " connected: handed off");
            if (config_.inherited_socket) {
                // The manager starts a successor when this process is gone, not beside it.
                sessions_.leave_mcp_to_the_next();
                if (begins && !leaving_) {
                    await_handoff();
                }
            }
            return;
        }
        if (draining_ || pending->buffer.size() != 0) {
            return; // draining, or bytes before our reply: closing tells the client
        }
        reply(pending->stream, true);
        if (hello.value().resumes) {
            info("a session of version " + hello.value().version + " goes on here");
        }
        sessions_.open(std::move(pending->stream), hello.value().kind,
                       session::FrontEndContext{.registry = &registry(),
                                                .process = &process_,
                                                .cwd = hello.value().cwd,
                                                .resumed = hello.value().resumes});
        sweeper_.sweep_if_due();
        review();
    }

    void control(const std::shared_ptr<Pending>& pending, const std::string& command) {
        constexpr auto response_timeout = std::chrono::seconds(5);
        if (command == "stop") {
            write_all(pending->stream.native_handle(), "draining\n");
            drain(Parting::ends);
            return;
        }
        detail::send_control_response(
            std::move(pending->stream),
            detail::control_text(command, [&] { return answer_to(command); }), response_timeout);
    }

    std::string answer_to(const std::string& command) {
        if (leaving_) { // the workspaces are being unloaded: nobody is left to ask
            throw core::Cancelled("daemon", "the daemon is stopping", "ask again: the next one");
        }
        if (command == "status") {
            return detail::status_text(registry(), process_, log_);
        }
        if (command == "status --json") {
            rpc::MutDoc doc;
            const auto data = doc.object();
            detail::set_status(registry(), process_, log_, doc, data);
            return doc.write(data);
        }
        if (command == "stats") {
            return "status: ok\n" + detail::stats_text(stats());
        }
        if (command == "stats --json") {
            return detail::stats_json(stats());
        }
        return "unknown command '" + command + "' (status, stats, stop)\n";
    }

    void session_gone() {
        if (draining_ && sessions_.empty()) {
            unload();
        }
        review();
    }

    /// Stops listening; unless the sessions stay, closes every one too, and the second time
    /// it is asked for that, ends the wait it is in.
    void drain(Parting sessions) {
        const bool close_sessions = sessions != Parting::stays;
        if (!draining_) {
            draining_ = true;
            listener_.close();
            instance_.reset(); // a successor may start now; cache writer locks stay ours
            tell_manager("STOPPING=1");
        }
        if (close_sessions && closing_) {
            hurry("asked again");
            return;
        }
        if (close_sessions) {
            closing_ = true;
            await_drain();
            sessions_.close_all(sessions);
        }
        if (sessions_.empty()) {
            unload();
        }
    }

    /// Bounds the wait that begins now.
    void await_drain() {
        drain_deadline_.expires_after(config_.drain_patience);
        drain_deadline_.async_wait([this](const std::error_code& error) {
            if (!error) {
                hurry("waited " + std::to_string(config_.drain_patience.count()) + " ms");
            }
        });
    }

    /// Bounds how long the sessions that stay keep the successor of a service manager waiting:
    /// systemd would kill this process some time, launchd never does.
    void await_handoff() {
        drain_deadline_.expires_after(config_.handoff_patience);
        drain_deadline_.async_wait([this](const std::error_code& error) {
            if (!error && !closing_ && !leaving_) {
                info("handoff: waited " + std::to_string(config_.handoff_patience.count()) +
                     " ms, ending " + std::to_string(sessions_.count()) + " session(s)");
                drain(Parting::goes_on);
            }
        });
    }

    /// Ends the wait the drain is in: for the answers in flight, then for what is left.
    void hurry(const std::string& why) {
        const std::string left = std::to_string(sessions_.count()) + " session(s) still at work";
        if (!leaving_) {
            log_.log(core::LogLevel::warn, "drain: " + why + ", closing " + left);
            sessions_.abort_all();
            unload();
            return;
        }
        log_.log(core::LogLevel::warn, "drain: " + why + ", leaving with " + left +
                                           (unloading_ ? " and workspaces not unloaded" : ""));
        config_.leave_now();
    }

    /// Checkpoints every workspace and lets its cache lock go, which a successor waits
    /// for; done with no session left, the drain is over. On a thread of its own: this one
    /// goes on hearing signals and the deadline.
    void unload() {
        if (!leaving_) {
            leaving_ = true;
            maintenance_.cancel();
            await_drain();
        }
        if (unloading_) {
            return;
        }
        unloading_ = true;
        unloader_ = std::jthread(
            [this, nobody_asks = sessions_.empty(), alive = asio::make_work_guard(io_)] {
                const crash::ThreadScope thread("unload");
                try {
                    unload_workspaces(nobody_asks);
                } catch (const std::exception& e) {
                    log_.log(core::LogLevel::error, std::string("unloading failed: ") + e.what());
                }
                sweeper_.join();
                asio::post(io_, [this, nobody_asks] {
                    unloading_ = false;
                    if (nobody_asks) {
                        finish();
                    } else if (sessions_.empty()) {
                        unload(); // the last one went meanwhile
                    }
                });
            });
    }

    /// Each on its host's thread, so one on a disk that does not answer holds up no other.
    void unload_workspaces(bool nobody_asks) {
        auto hosts = registry().hosts();
        std::vector<std::future<void>> unloads;
        for (const auto& host : hosts) {
            if (host->has_thread()) {
                unloads.push_back(host->evict());
            }
        }
        if (nobody_asks) {
            hosts.clear();
            registry_.reset(); // gives up a load that is under way
        }
        for (const auto& unload : unloads) {
            unload.wait();
        }
    }

    void finish() {
        std::error_code ignored;
        maintenance_.cancel();
        idle_timer_.cancel();
        drain_deadline_.cancel();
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
        if (!sessions_.empty() || !registry().idle()) {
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
        maintaining_ = false;
        maintenance_.cancel();
        if (config_.idle_exit.count() != 0) {
            await_idle_exit();
        }
        sweeper_.reap(); // finished: hand its stack back too
        // Pools and indexes just went, and nothing parses until a session
        // comes: drop the compiled queries too, then hand the heap back.
        session::drop_queries(config_.registry.host);
        release_memory();
        info("at rest: no session, nothing loaded");
    }

    void await_idle_exit() {
        idle_timer_.expires_after(config_.idle_exit);
        idle_timer_.async_wait([this](const std::error_code& error) {
            if (!error && at_rest_) { // a session may have arrived after it fired
                info("idle for " + std::to_string(config_.idle_exit.count()) + " ms: exiting");
                drain(Parting::ends);
            }
        });
    }

    void maintain() {
        maintenance_.expires_after(config_.maintenance);
        maintenance_.async_wait([this](const std::error_code& error) {
            if (error || !maintaining_ || leaving_) {
                return;
            }
            maintain();        // first: it goes on whatever this round meets
            registry().tick(); // evictions start here; their threads are joined next time
            if (const auto unloads = registry().unloads(); unloads != unloads_seen_) {
                unloads_seen_ = unloads;
                sessions_.release_free_heaps(); // they stay, the workspace's memory must not
            }
            review();
        });
    }

    Stats stats() {
        const auto hosts = registry().hosts();
        const auto loaded = std::ranges::count_if(hosts, [](const auto& h) { return h->loaded(); });
        Stats out{{"pid", process_.pid}};
        const auto add = [&](std::string_view key, auto n) {
            out.emplace_back(key, static_cast<std::int64_t>(n));
        };
        if (const auto f = read_footprint("/proc/self")) {
            add("threads", f->threads);
            add("anon_rss", f->anon_rss);
            add("mapped_rss", f->mapped_rss);
            add("context_switches", f->context_switches);
        }
        add("memory_budget", registry().options().memory_budget);
        add("interactive_threads", sessions_.workers());
        add("sessions", sessions_.count());
        add("lsp_clients", sessions_.count(ClientKind::lsp));
        add("mcp_clients", sessions_.count(ClientKind::mcp));
        add("workspaces", hosts.size());
        add("workspaces_loaded", loaded);
        out.emplace_back("at_rest", at_rest_);
        add("idle_exit_ms", config_.idle_exit.count());
        out.emplace_back("socket_activated", config_.inherited_socket.has_value());
        return out;
    }

    /// Whoever asks once it is gone asks a daemon that is leaving: `leaving_` and `draining_`
    /// keep that from happening.
    session::WorkspaceRegistry& registry() {
        if (!registry_) {
            throw core::InvariantError("daemon::Server::registry", "the workspaces are unloaded",
                                       "ask nothing of them once the daemon is leaving");
        }
        return *registry_;
    }

    DaemonConfig config_;
    core::Logger& log_;
    std::optional<core::FileLock> instance_;
    session::ProcessInfo process_;
    /// Until the last session is gone and `unload_workspaces` took it down.
    std::optional<session::WorkspaceRegistry> registry_;
    asio::io_context io_;
    Listener listener_;
    asio::steady_timer maintenance_;
    asio::steady_timer idle_timer_;
    asio::steady_timer drain_deadline_;
    asio::signal_set signals_;
    Sessions sessions_;
    CacheSweeper sweeper_;
    std::vector<std::weak_ptr<Pending>> handshakes_;
    std::uint64_t unloads_seen_ = 0;
    bool maintaining_ = false;
    bool at_rest_ = false;
    bool draining_ = false; // it listens no more
    bool closing_ = false;  // every session was told to end
    bool leaving_ = false;  // the registry is `unloader_`'s
    bool unloading_ = false;
    std::jthread unloader_; // last: joined before anything it uses dies
};

} // namespace

int serve_daemon(DaemonConfig config, std::optional<core::FileLock> instance, core::Logger& log,
                 const core::Clock& clock) {
#if !defined(_WIN32)
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR || std::signal(SIGHUP, SIG_IGN) == SIG_ERR) {
        throw core::IoError("daemon", "cannot ignore SIGPIPE / SIGHUP", "report the platform");
    }
#endif
    raise_descriptor_limit();
    Server server(std::move(config), std::move(instance), log, clock);
    return server.run();
}

} // namespace ulsp::daemon
