// The daemon's server in-process: its one I/O thread serves every session, so what one
// session's client does, or leaves undone, must never hold it (docs/engine/daemon.md).
#include "../core/holding_clock.hpp"
#include "../core/temp_dir.hpp"
#include "../rpc/harness.hpp"
#include "analysis/parse/language_registry.hpp"
#include "daemon/server.hpp"
#include "daemon/socket.hpp"
#include "endpoint_dir.hpp"
#include "engine/cache/location.hpp"
#include "engine/lsp/uri.hpp"
#include "engine/session/cache_writer.hpp"
#include "engine/version.h"
#include "engine/watch/null_watcher.hpp"
#include "no_new_threads.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#if defined(__linux__)
#include "activation.hpp"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using daemon::ClientKind;

constexpr auto limit = 30s;

/// One client's end of a connection, past the handshake. Every wait is bounded.
class Client {
public:
    Client(const fs::path& socket, ClientKind kind, const std::string& version = version_string(),
           bool resumes = false) {
        auto stream = daemon::connect_local(socket);
        if (!stream) {
            ADD_FAILURE() << "nothing listens at " << socket;
            return;
        }
        stream_ = std::move(*stream);
        daemon::limit_waits(stream_.get(), limit);
        send(daemon::encode(daemon::Hello{version, kind, socket, resumes}));
        const auto reply = daemon::parse_reply(read_line());
        EXPECT_TRUE(reply && reply.value().ok) << "the daemon did not say hello";
    }

    void send(const std::string& bytes) const {
        EXPECT_TRUE(daemon::write_all(stream_.get(), bytes));
    }

    /// Whether the daemon goes on reading `bytes`.
    bool takes(const std::string& bytes) const {
        daemon::limit_waits(stream_.get(), 1s);
        return daemon::write_all(stream_.get(), bytes);
    }

    /// "" when none came in time.
    std::string read_line() const {
        return daemon::read_line(stream_.get(), daemon::max_handshake_line).value_or("");
    }

    void send_lsp(const std::string& body) const {
        send("Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
    }

    /// Whether `text` comes, in a line of its own or not.
    bool reads(const std::string& text) const {
        std::string got;
        std::array<char, 4096> more{};
        while (got.find(text) == std::string::npos) {
            const auto size = daemon::read_some(stream_.get(), more);
            if (size == 0) {
                return false;
            }
            got.append(more.data(), size);
        }
        return true;
    }

    /// Whether the daemon closes the connection, after whatever it still sends.
    bool ends() const {
        const auto began = std::chrono::steady_clock::now();
        (void)rest();
        return std::chrono::steady_clock::now() - began < limit; // else the read gave up
    }

    /// The exit code the daemon ends the session with; nullopt when it closes without one.
    std::optional<int> exit_code() const {
        daemon::SessionEnd end;
        end.take(rest());
        return end.exit_code();
    }

private:
    /// All that comes until the daemon closes.
    std::string rest() const {
        std::string got;
        std::array<char, 4096> more{};
        while (const auto size = daemon::read_some(stream_.get(), more)) {
            got.append(more.data(), size);
        }
        return got;
    }

    daemon::OwnedHandle stream_;
};

class EngineDaemonServer : public testing::Test {
protected:
    /// `patience`: DaemonConfig::drain_patience, longer than any test unless it says so.
    /// `activated`: a service manager started it, and holds its socket.
    explicit EngineDaemonServer(std::chrono::milliseconds patience = 1h, bool activated = false) {
        test::make_chain_repo(repo(), "alpha", 3);
        daemon::DaemonConfig config;
        config.paths = daemon::daemon_paths(endpoint_.path().string(), 7, endpoint_.path());
        fs::create_directories(config.paths.dir);
        config.cache_base = scratch_.path() / "cache";
        config.idle_exit = 0ms;
        config.maintenance = 1h; // its tick reads the clock a test holds
        config.drain_patience = patience;
        config.handoff_patience = 0ms;
        config.leave_now = [this] { ++left_; }; // a process would be gone
        config.registry.host.registry = &analysis::parse::LanguageRegistry::builtin();
        config.registry.host.clock = &host_clock_;
        cache_env_.xdg_cache_home = config.cache_base.string();
        config.registry.host.cache_env = cache_env_;
        config.registry.host.threads = 2;
        config.registry.host.watcher = [](const fs::path&) {
            return std::make_unique<watch::NullWatcher>();
        };
        socket_ = config.paths.socket;
#if defined(__linux__)
        if (activated) {
            config.inherited_socket = test::listen_at(socket_);
        }
#else
        EXPECT_FALSE(activated);
#endif
        auto instance = core::FileLock::try_lock(config.paths.instance_lock);
        served_ =
            std::async(std::launch::async, [this, config = std::move(config),
                                            instance = std::move(instance).value()]() mutable {
                return daemon::serve_daemon(std::move(config), std::move(instance), log_, clock_);
            });
        EXPECT_TRUE(test::wait_until([this] { return listens(); }, limit));
    }

    ~EngineDaemonServer() override {
        host_clock_.release();
        clock_.release();
        if (served_.valid()) {
            stop();
        }
    }

    EngineDaemonServer(const EngineDaemonServer&) = delete;
    EngineDaemonServer& operator=(const EngineDaemonServer&) = delete;
    EngineDaemonServer(EngineDaemonServer&&) = delete;
    EngineDaemonServer& operator=(EngineDaemonServer&&) = delete;

    fs::path repo() const { return scratch_.path() / "repo"; }

    fs::path other() const { return scratch_.path() / "other"; }

    void stop() const { Client(socket_, ClientKind::control).send("stop\n"); }

    /// The number `ulsp daemon stats` has for `key`; nullopt when no answer came.
    std::optional<int> stat(const std::string& key) const {
        return stat(Client(socket_, ClientKind::control), key);
    }

    /// The same, asked by a client that was there before the daemon stopped listening.
    static std::optional<int> stat(const Client& asks, const std::string& key) {
        asks.send("stats\n");
        for (std::string line = asks.read_line(); !line.empty(); line = asks.read_line()) {
            if (line.starts_with(key + ": ")) {
                return std::stoi(line.substr(key.size() + 2));
            }
        }
        return std::nullopt;
    }

    /// An editor on `repo()`, whose folder a worker is opening on a disk that does
    /// not answer.
    Client stuck_editor() {
        host_clock_.hold_next();
        Client editor(socket_, ClientKind::lsp);
        editor.send_lsp(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":)"
                        R"({"capabilities":{},"workspaceFolders":[{"name":"r","uri":")" +
                        lsp::path_to_uri(repo()) + R"("}]}})");
        EXPECT_TRUE(host_clock_.holds(limit)) << "nobody opened the folder";
        EXPECT_TRUE(editor.read_line().starts_with("Content-Length: "))
            << "`initialize` waited for the folder";
        return editor;
    }

    bool listens() const { return daemon::connect_local(socket_).has_value(); }

    /// Another session starts and is answered.
    void expect_others_are_served() const {
        const Client agent(socket_, ClientKind::mcp);
        agent.send(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":)"
                   R"({"protocolVersion":"2025-06-18","capabilities":{}}})"
                   "\n");
        EXPECT_NE(agent.read_line().find("protocolVersion"), std::string::npos);
    }

    test::TempDir scratch_;
    test::EndpointDir endpoint_;
    test::HoldingClock clock_;      // the sessions'
    test::HoldingClock host_clock_; // the workspaces'
    std::atomic<int> left_{0};      // how often it would have left with work that does not end
    core::Logger log_{test::quiet_log(), clock_};
    cache::CacheEnv cache_env_;
    fs::path socket_;
    std::future<int> served_;
};

TEST_F(EngineDaemonServer, AnEditorOnAStuckDiskHoldsUpNoOtherSession) {
    const Client editor = stuck_editor();
    expect_others_are_served();
}

// Its connection is gone at once; what it asked for is not. The session goes when the
// worker comes back, and nobody waits for that.
TEST_F(EngineDaemonServer, ASessionThatLeavesWithWorkInFlightHoldsUpNoOther) {
    const Client editor = stuck_editor();
    editor.send_lsp(R"({"jsonrpc":"2.0","method":"exit"})");
    EXPECT_TRUE(editor.ends());
    expect_others_are_served();
    EXPECT_EQ(stat("lsp_clients"), 1) << "a worker still runs for it";
    host_clock_.release();
    EXPECT_TRUE(test::wait_until([&] { return stat("lsp_clients") == 0; }, limit));
    EXPECT_TRUE(test::wait_until([&] { return stat("interactive_threads") == 0; }, limit))
        << "the last session's workers are joined";
}

// Its diagnostics are published from a thread of the session's own, which may be in a large
// file, or on that disk, as the editor goes.
TEST_F(EngineDaemonServer, AnEditorThatLeavesInTheMiddleOfItsDiagnosticsHoldsUpNoOther) {
    const Client editor(socket_, ClientKind::lsp);
    editor.send_lsp(
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"capabilities":{}}})");
    editor.send_lsp(
        R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":)"
        R"({"uri":"untitled:a","languageId":"typescript","version":1,"text":"let a;"}}})");
    // On the document's lane: answered, the publisher knows of it, and only looks at the clock.
    editor.send_lsp(R"({"jsonrpc":"2.0","id":2,"method":"textDocument/documentSymbol","params":)"
                    R"({"textDocument":{"uri":"untitled:a"}}})");
    ASSERT_TRUE(editor.reads(R"("id":2)"));
    clock_.hold_next();
    ASSERT_TRUE(clock_.holds(limit)) << "nothing was to be published";
    editor.send_lsp(R"({"jsonrpc":"2.0","method":"exit"})");
    EXPECT_TRUE(editor.ends());
    expect_others_are_served();
    EXPECT_EQ(stat("lsp_clients"), 1) << "its thread still runs";
    clock_.release();
    EXPECT_TRUE(test::wait_until([&] { return stat("lsp_clients") == 0; }, limit));
}

TEST_F(EngineDaemonServer, StoppedItWaitsForTheWorkOfASessionThatLeft) {
    const Client asks(socket_, ClientKind::control);
    const Client editor = stuck_editor();
    editor.send_lsp(R"({"jsonrpc":"2.0","method":"exit"})");
    EXPECT_TRUE(editor.ends());
    stop();
    EXPECT_TRUE(test::wait_until([&] { return !listens(); }, limit));
    EXPECT_EQ(stat(asks, "lsp_clients"), 1) << "it was told to stop, and a worker still runs";
    host_clock_.release();
    ASSERT_EQ(served_.wait_for(limit), std::future_status::ready);
    EXPECT_EQ(served_.get(), 0);
    EXPECT_EQ(left_, 0);
}

// A disk that does not answer may never do: each further `stop`, or signal, ends the wait the
// drain is in. What does end is still done: another repository is checkpointed and its cache
// given to whoever comes next.
TEST_F(EngineDaemonServer, StoppedAgainItLeavesWithoutTheWorkThatDoesNotEnd) {
    test::make_chain_repo(other(), "beta", 3);
    const Client editor = stuck_editor(); // first: a loaded workspace reads that clock too
    const Client agent(socket_, ClientKind::mcp);
    agent.send(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":)"
               R"({"protocolVersion":"2025-06-18","capabilities":{}}})"
               "\n"
               R"({"jsonrpc":"2.0","method":"notifications/initialized"})"
               "\n"
               R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"settle",)"
               R"("arguments":{"projectPath":")" +
               other().generic_string() + "\"}}}\n");
    ASSERT_TRUE(agent.reads(R"("id":2)"));
    session::CacheWriterLock successor(cache::cache_dir_for(fs::canonical(other()), cache_env_));
    ASSERT_FALSE(successor.try_acquire()) << "the daemon does not write that cache";

    const Client asks(socket_, ClientKind::control);
    const Client again(socket_, ClientKind::control);
    const Client and_again(socket_, ClientKind::control);
    stop();
    EXPECT_TRUE(agent.ends()) << "nothing was in flight for it";
    EXPECT_EQ(stat(asks, "lsp_clients"), 1) << "its answer is waited for";
    again.send("stop\n");
    EXPECT_TRUE(editor.ends());
    EXPECT_TRUE(test::wait_until([&] { return successor.try_acquire(); }, limit));
    EXPECT_EQ(left_, 0);
    and_again.send("stop\n");
    EXPECT_TRUE(test::wait_until([&] { return left_ == 1; }, limit));
    host_clock_.release();
    ASSERT_EQ(served_.wait_for(limit), std::future_status::ready);
    EXPECT_EQ(served_.get(), 0);
}

// Each answer names the method again, so 64 MiB of questions are as much to answer: the
// daemon stops reading, and the client's own write waits.
TEST_F(EngineDaemonServer, AClientThatDoesNotReadIsNotReadOnAndHoldsUpNoOther) {
    constexpr int questions = 1024;
    const std::string method(std::size_t{64} << 10, 'm');
    const std::string body = R"({"jsonrpc":"2.0","id":1,"method":")" + method + R"("})";
    for (const ClientKind kind : {ClientKind::mcp, ClientKind::lsp}) {
        const Client silent(socket_, kind);
        const std::string message =
            kind == ClientKind::mcp
                ? body + "\n"
                : "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        int taken = 0;
        while (taken < questions && silent.takes(message)) {
            ++taken;
        }
        EXPECT_LT(taken, questions) << "all of it was read, and every answer kept";
        EXPECT_GT(taken, questions / 8) << "it stopped long before the limit";
        expect_others_are_served();
    }
}

// Its answers fill the socket: they are never written, and closing it waited for that.
TEST_F(EngineDaemonServer, StoppedAgainItClosesOnAClientThatDoesNotRead) {
    const Client asks(socket_, ClientKind::control);
    const Client again(socket_, ClientKind::control);
    const Client agent(socket_, ClientKind::mcp);
    agent.send(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":)"
               R"({"protocolVersion":"2025-06-18","capabilities":{}}})"
               "\n"
               R"({"jsonrpc":"2.0","method":"notifications/initialized"})"
               "\n");
    for (int id = 2; id < 500; ++id) {
        agent.send(R"({"jsonrpc":"2.0","method":"tools/list","id":)" + std::to_string(id) + "}\n");
    }
    stop();
    EXPECT_TRUE(test::wait_until([&] { return !listens(); }, limit));
    EXPECT_EQ(stat(asks, "mcp_clients"), 1);
    again.send("stop\n");
    ASSERT_EQ(served_.wait_for(limit), std::future_status::ready);
    EXPECT_EQ(served_.get(), 0);
    EXPECT_EQ(left_, 0) << "nothing hung";
}

// `ulsp daemon stop`: somebody wants it gone, and its sessions with it.
TEST_F(EngineDaemonServer, StoppedItEndsItsSessions) {
    const Client agent(socket_, ClientKind::mcp);
    const Client editor(socket_, ClientKind::lsp);
    stop();
    EXPECT_EQ(agent.exit_code(), 0);
    EXPECT_EQ(editor.exit_code(), 1) << "it never said `shutdown`";
    ASSERT_EQ(served_.wait_for(limit), std::future_status::ready);
    EXPECT_EQ(served_.get(), 0);
}

// After an update the shim is the old binary. A new session of that version is handed off.
TEST_F(EngineDaemonServer, ASessionThatOutlivedItsDaemonIsTakenFromAnyVersion) {
    const Client agent(socket_, ClientKind::mcp, "0.0.0-other", true);
    agent.send(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":)"
               R"({"protocolVersion":"2025-06-18","capabilities":{}}})"
               "\n");
    EXPECT_NE(agent.read_line().find("protocolVersion"), std::string::npos);
    expect_others_are_served();
}

#if !defined(_WIN32)
// What `systemctl restart` sends. An agent's shim takes a stream that closes without an exit
// code to the next daemon.
TEST_F(EngineDaemonServer, ASignalLeavesAgentsToTheNextDaemonAndEndsEditors) {
    const Client agent(socket_, ClientKind::mcp);
    const Client editor(socket_, ClientKind::lsp);
    agent.send(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":)"
               R"({"protocolVersion":"2025-06-18","capabilities":{}}})"
               "\n");
    EXPECT_NE(agent.read_line(), "");
    ASSERT_EQ(std::raise(SIGTERM), 0);
    EXPECT_EQ(agent.exit_code(), std::nullopt);
    EXPECT_EQ(editor.exit_code(), 1);
    ASSERT_EQ(served_.wait_for(limit), std::future_status::ready);
    EXPECT_EQ(served_.get(), 0);
}

TEST_F(EngineDaemonServer, ASecondSignalIsHeardToo) {
    const Client editor = stuck_editor();
    ASSERT_EQ(std::raise(SIGTERM), 0);
    EXPECT_TRUE(test::wait_until([&] { return !listens(); }, limit));
    ASSERT_EQ(std::raise(SIGTERM), 0);
    EXPECT_TRUE(editor.ends());
    host_clock_.release();
    ASSERT_EQ(served_.wait_for(limit), std::future_status::ready);
    EXPECT_EQ(served_.get(), 0);
}
#endif

#if defined(__linux__)
// Any handler may throw. This one has no thread for the first session's pool.
TEST_F(EngineDaemonServer, ASessionItCannotOpenIsThatClientsFailure) {
    {
        const test::NoNewThreads at_the_limit;
        if (!at_the_limit.binds()) {
            GTEST_SKIP() << "RLIMIT_NPROC does not bind this user (root)";
        }
        const Client agent(socket_, ClientKind::mcp);
        EXPECT_TRUE(agent.ends());
    }
    expect_others_are_served();
}
#endif

/// Whose drain waits for nothing.
class EngineDaemonServerWithoutPatience : public EngineDaemonServer {
protected:
    EngineDaemonServerWithoutPatience() : EngineDaemonServer(0ms) {}
};

TEST_F(EngineDaemonServerWithoutPatience, StoppedItLeavesWithoutTheWorkThatDoesNotEnd) {
    const Client editor = stuck_editor();
    stop();
    EXPECT_TRUE(editor.ends());
    EXPECT_TRUE(test::wait_until([&] { return left_ == 1; }, limit));
    host_clock_.release();
    ASSERT_EQ(served_.wait_for(limit), std::future_status::ready);
    EXPECT_EQ(served_.get(), 0);
}

#if defined(__linux__)
class EngineDaemonServerOfAManager : public EngineDaemonServer {
protected:
    EngineDaemonServerOfAManager() : EngineDaemonServer(1h, true) {
        expect_others_are_served(); // the socket listened before it did
    }

    bool refuses_another_version() const {
        const auto stream = daemon::connect_local(socket_);
        if (!stream) {
            return false;
        }
        daemon::limit_waits(stream->get(), limit);
        EXPECT_TRUE(daemon::write_all(
            stream->get(), daemon::encode(daemon::Hello{"0.0.1", ClientKind::mcp, repo()})));
        const auto line = daemon::read_line(stream->get(), daemon::max_handshake_line);
        return line && !daemon::parse_reply(*line).value().ok;
    }
};

// The manager starts the same again as soon as this one is gone. Five times in ten seconds, and
// systemd gives the service up, and its socket: nothing answers there any more.
TEST_F(EngineDaemonServerOfAManager, JustStartedItMakesNoWayForAnotherVersion) {
    clock_.advance(daemon::activated_rest - 1ms);
    for (int time = 0; time < 3; ++time) {
        EXPECT_TRUE(refuses_another_version());
    }
    expect_others_are_served();

    clock_.advance(1ms); // by now an update may have put that version in its place
    EXPECT_TRUE(refuses_another_version());
    ASSERT_EQ(served_.wait_for(limit), std::future_status::ready);
    EXPECT_EQ(served_.get(), 0);
}

// launchd starts no daemon beside this one, and never kills it: the client that came would wait
// for its answer until somebody closes the editor.
TEST_F(EngineDaemonServerOfAManager, AnEditorDoesNotKeepTheNextDaemonForEver) {
    const Client editor(socket_, ClientKind::lsp);
    const Client agent(socket_, ClientKind::mcp);
    clock_.advance(daemon::activated_rest);
    EXPECT_TRUE(refuses_another_version());
    EXPECT_EQ(agent.exit_code(), std::nullopt) << "it goes on at the next";
    EXPECT_EQ(editor.exit_code(), 1);
    ASSERT_EQ(served_.wait_for(limit), std::future_status::ready);
    EXPECT_EQ(served_.get(), 0);
}
#endif

} // namespace
