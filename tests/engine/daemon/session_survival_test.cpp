// An agent's session outlives the daemon it runs on (docs/engine/daemon.md): the shim takes it
// to the next one, and its client sees one server. Real daemons, of one version; of two, and
// through `ulsp update`, in tests/engine/update/upgrade_test.cpp.
#include "daemon/shim.hpp"
#include "daemon_fixture.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/error.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/rpc/json.hpp"
#include "engine/version.h"

#include <asio/io_context.hpp>
#include <asio/post.hpp>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using test::field;

/// Something in the place of a daemon: listens where the shims look, and has `serve` talk to
/// each that comes, one after the other, on a thread of its own.
class StandIn {
public:
    using Serve = std::function<void(daemon::NativeHandle)>;

    StandIn(const daemon::DaemonPaths& paths, Serve serve)
        : lock_(core::FileLock::try_lock(paths.instance_lock)), listener_(io_, paths.socket),
          serve_(std::move(serve)) {
        EXPECT_TRUE(lock_) << "a daemon runs";
        listener_.start([this](transport::NativeStream client) {
            ++came_;
#if !defined(_WIN32)
            client.native_non_blocking(false); // from the listener's, on macOS
#endif
            serve_(client.native_handle());
        });
        thread_ = std::jthread([this] { io_.run(); });
    }

    ~StandIn() {
        asio::post(io_, [this] { listener_.close(); });
        thread_.join();
    }

    StandIn(const StandIn&) = delete;
    StandIn& operator=(const StandIn&) = delete;
    StandIn(StandIn&&) = delete;
    StandIn& operator=(StandIn&&) = delete;

    int came() const { return came_; }

private:
    asio::io_context io_;
    std::optional<core::FileLock> lock_;
    daemon::Listener listener_;
    Serve serve_;
    std::atomic<int> came_{0};
    std::jthread thread_;
};

std::string hear(daemon::NativeHandle client) {
    return daemon::read_line(client, daemon::max_handshake_line).value_or("");
}

std::string id_of(const std::string& line) {
    rpc::MutDoc doc;
    return doc.write(doc.copy(rpc::JsonDoc::parse(line).root().require("id")));
}

class SessionSurvival : public test::DaemonWorld {
protected:
    SessionSurvival() { test::make_chain_repo(repo("a"), "alpha", 5); }

    static std::string pid(const Session& session) {
        return field(session.client->tool("status"), "pid");
    }

    /// The daemon dies as with `kill -9`, a crash, or the kernel out of memory.
    void kill_daemon() const {
        const auto running = daemon_pid();
        ASSERT_GT(running, 0);
        ASSERT_TRUE(terminate(running));
        ASSERT_TRUE(test::wait_until([&] { return !alive(running); }));
    }

    static void expect_a_clean_end(const Session& session) {
        session.process->close_input();
        EXPECT_EQ(session.process->read_line(), std::nullopt) << "more than was asked for";
        EXPECT_EQ(session.process->wait(), 0);
    }
};

TEST_F(SessionSurvival, AKilledDaemonIsReplacedUnderItsSessions) {
    const auto first = mcp(repo("a"));
    const auto second = mcp(repo("a"));
    ASSERT_TRUE(test::settled(first.client->settle()));
    const std::string before = pid(first);
    ASSERT_EQ(pid(second), before);
    for (int time = 0; time < 2; ++time) { // and the next one's death is like the first's
        kill_daemon();
        EXPECT_NE(first.client->tool("search", R"({"query":"alphaFn3"})").find("src/d0/alpha_3.ts"),
                  std::string::npos);
    }
    EXPECT_NE(pid(first), before);
    EXPECT_EQ(pid(second), pid(first)) << "one daemon for both";
    expect_a_clean_end(first);
    expect_a_clean_end(second);
}

TEST_F(SessionSurvival, ASessionNobodyUsesStartsNoDaemon) {
    const auto session = mcp(repo("a"));
    kill_daemon();
    EXPECT_EQ(daemon_pid(), 0);
    session.process->close_input();
    EXPECT_EQ(session.process->wait(), 0) << "nothing was owed";
    EXPECT_EQ(daemon_pid(), 0);
}

// A killed daemon takes the epochs since its last checkpoint with it (every five minutes, after
// the first), and the next one counts on from there: the client's number is another change's.
TEST_F(SessionSurvival, AnEpochOfTheDaemonBeforeIsNotCompared) {
    const auto session = mcp(repo("a"));
    ASSERT_TRUE(test::settled(session.client->settle()));
    const auto epoch = [](const Session& asks) {
        const std::string index = field(asks.client->settle(), "index"); // "epoch 2 · ..."
        return std::stoull(index.substr(index.find(' ')));
    };
    const auto changes = [&](std::uint64_t since) {
        return session.client->tool("changes_since", R"({"epoch":)" + std::to_string(since) + "}");
    };
    const auto edit = [&](const std::string& name) {
        test::write_file(repo("a") / "src" / (name + ".ts"),
                         "export function " + name + "(): void {}\n");
    };
    edit("beforeIt");
    const std::uint64_t old = epoch(session);
    kill_daemon();
    const auto other = mcp(repo("a")); // whose agent works on while this one is quiet
    std::uint64_t reached = 0;
    for (int i = 0; reached <= old && i < 10; ++i) {
        edit("sinceThen" + std::to_string(i));
        reached = epoch(other);
    }
    ASSERT_GT(reached, old);
    const std::string answer = changes(old);
    EXPECT_TRUE(answer.starts_with("status: not_found\n"))
        << "and without the first change since:\n"
        << answer;

    const std::uint64_t now = epoch(session);
    edit("theLast");
    ASSERT_TRUE(test::settled(session.client->settle()));
    EXPECT_NE(changes(now).find("theLast"), std::string::npos) << "its own it does compare";
}

#if !defined(_WIN32)
TEST_F(SessionSurvival, ACallInFlightIsAnsweredByTheNextDaemon) {
    const auto session = mcp(repo("a"));
    ASSERT_TRUE(test::settled(session.client->settle()));
    const auto old = daemon_pid();
    ASSERT_EQ(::kill(old, SIGSTOP), 0); // it takes the call, and never answers
    auto answer = std::async(std::launch::async, [&] {
        return session.client->tool("search", R"({"query":"alphaFn3"})");
    });
    EXPECT_EQ(answer.wait_for(50ms), std::future_status::timeout);
    ASSERT_TRUE(terminate(old));
    ASSERT_EQ(answer.wait_for(60s), std::future_status::ready);
    EXPECT_NE(answer.get().find("src/d0/alpha_3.ts"), std::string::npos);
    expect_a_clean_end(session);
}

// The daemon reads nothing more from it, and then is gone: with 16 MB of answers that wait, some of
// them half written, and questions it never took.
TEST_F(SessionSurvival, AClientThatReadsNothingLosesNoAnswerToAKill) {
    constexpr int questions = 512;
    const std::string method(std::size_t{64} << 10U, 'm'); // which its answer names again
    const auto session = mcp(repo("a"));
    std::atomic<int> asked{0};
    std::jthread asking([&] {
        for (; asked < questions; ++asked) {
            session.process->write(R"({"jsonrpc":"2.0","id":)" + std::to_string(1000 + asked) +
                                   R"(,"method":")" + method + "\"}\n");
        }
    });
    ASSERT_TRUE(test::wait_until([&] {
        const int before = asked;
        return before > questions / 2 && !test::wait_until([&] { return asked != before; }, 500ms);
    })) << "the daemon reads on";
    EXPECT_LT(asked, questions);
    kill_daemon();
    std::map<std::string, int> answered;
    for (int i = 0; i < questions; ++i) {
        const auto line = session.process->read_line();
        ASSERT_TRUE(line) << "after " << i << " answers";
        ++answered[id_of(*line)];
    }
    asking.join();
    EXPECT_EQ(answered.size(), questions) << "each once";
    EXPECT_NE(pid(session), "") << "and it goes on";
    expect_a_clean_end(session);
}

// `systemctl --user restart`, or a `kill`: everything is answered, then the daemon goes.
TEST_F(SessionSurvival, ASignalledDaemonLeavesItsSessionsToTheNext) {
    const auto session = mcp(repo("a"));
    const auto old = daemon_pid();
    ASSERT_EQ(::kill(old, SIGTERM), 0);
    ASSERT_TRUE(test::wait_until([&] { // it may answer some more before it hears the signal
        EXPECT_NE(pid(session), "");
        return !alive(old);
    })) << "it waits for its session to end";
    EXPECT_NE(pid(session), std::to_string(old));
    expect_a_clean_end(session);
}
#endif

// What a later version finds: this one's shim, with a session of its own. The words of it are
// fixed (units_test.cpp); this is their order.
TEST_F(SessionSurvival, ADaemonOfAnotherVersionTakesTheSession) {
    const auto session = mcp(repo("a"));
    kill_daemon();
    std::vector<std::string> heard;
    {
        const StandIn later(paths(), [&](daemon::NativeHandle client) {
            heard.push_back(hear(client));
            EXPECT_TRUE(daemon::write_all(client, "ulsp/1 ok 99.0.0 7\n"));
            for (int i = 0; i < 3; ++i) { // both lines of the handshake, and the call
                heard.push_back(hear(client));
            }
            EXPECT_TRUE(daemon::write_all(
                client, R"({"jsonrpc":"2.0","id":)" + id_of(heard.at(1)) +
                            R"(,"result":{"protocolVersion":"2025-06-18","serverInfo":{}}})"
                            "\n" +
                            R"({"jsonrpc":"2.0","id":)" + id_of(heard.at(3)) +
                            R"(,"result":{"content":[{"type":"text","text":"from 99"}],)" +
                            R"("isError":false}})" + "\n" + daemon::encode_ending(0)));
        });
        EXPECT_EQ(session.client->tool("status"), "from 99");
        EXPECT_EQ(session.process->wait(), 0) << "its exit code counts, too";
        EXPECT_EQ(later.came(), 1);
    }
    ASSERT_EQ(heard.size(), 4U);
    EXPECT_EQ(heard[0], "ulsp/1 resume " + std::string(version_string()) + " mcp " +
                            core::path_text(fs::canonical(repo("a"))));
    EXPECT_NE(heard[1].find(R"("method":"initialize")"), std::string::npos) << heard[1];
    EXPECT_NE(heard[1].find(R"("protocolVersion":"2025-06-18")"), std::string::npos) << heard[1];
    EXPECT_NE(heard[2].find("notifications/initialized"), std::string::npos) << heard[2];
    EXPECT_NE(heard[3].find("tools/call"), std::string::npos) << heard[3];
}

#if !defined(_WIN32)
// A second installation, and a service manager that starts the first one's daemon each time.
TEST_F(SessionSurvival, ANewSessionThatOnlyAnotherVersionAnswersSaysWhich) {
    cache::ensure_private_dir(paths().dir);
    const StandIn other(paths(), [](daemon::NativeHandle client) {
        (void)hear(client);
        EXPECT_TRUE(daemon::write_all(client, "ulsp/1 mismatch 99.0.0 7\n"));
    });
    test::Process shim({"/bin/sh", "-c", "exec '" ULSP_BINARY "' serve --mcp 2>&1"}, repo("a"),
                       env());
    const std::string why = shim.read_line().value_or("");
    EXPECT_NE(why.find("one of version 99.0.0 answers"), std::string::npos) << why;
    EXPECT_EQ(shim.wait(), 4);
    EXPECT_EQ(other.came(), 5) << "and no quicker than systemd takes it (activated_rest)";
}
#endif

// 1.2 and before hang up on `resume`, as does a daemon that is about to leave.
TEST_F(SessionSurvival, TheSearchForADaemonEnds) {
    cache::ensure_private_dir(paths().dir);
    const StandIn earlier(paths(), [](daemon::NativeHandle client) { (void)hear(client); });
    try {
        (void)daemon::resume_session(paths(), repo("a"), 300ms);
        ADD_FAILURE() << "nobody took it";
    } catch (const core::IoError& e) {
        EXPECT_NE(e.problem().find("300 ms"), std::string::npos) << e.what();
    }
    EXPECT_GT(earlier.came(), 1);
    EXPECT_LT(earlier.came(), 10) << "it asks less and less often";
}

// A full process table, or a cache on a disk that is not back yet: it passes, and the 40 s are for
// it too. (No daemon is ever spawned here: the lock for that is a directory.)
TEST_F(SessionSurvival, ALookThatFailsIsNotTheLastOne) {
    cache::ensure_private_dir(paths().dir);
    fs::create_directory(paths().spawn_lock);
    auto resumed = std::async(std::launch::async,
                              [&] { return daemon::resume_session(paths(), repo("a"), 60s); });
    EXPECT_EQ(resumed.wait_for(100ms), std::future_status::timeout) << "it gave up at once";
    const StandIn next(paths(), [](daemon::NativeHandle client) {
        (void)hear(client);
        EXPECT_TRUE(daemon::write_all(client, "ulsp/1 ok 99.0.0 7\n"));
    });
    EXPECT_NO_THROW((void)resumed.get());
    EXPECT_EQ(next.came(), 1);
}

TEST_F(SessionSurvival, WhatFailedToTheEndIsWhatItSays) {
    cache::ensure_private_dir(paths().dir);
    fs::create_directory(paths().spawn_lock);
    try {
        (void)daemon::resume_session(paths(), repo("a"), 100ms);
        ADD_FAILURE() << "there is no daemon";
    } catch (const core::IoError& e) {
        EXPECT_EQ(e.seam(), "core::FileLock") << e.what();
    }
}

TEST_F(SessionSurvival, ADaemonThatNeverAnswersIsNotWaitedForForEver) {
    cache::ensure_private_dir(paths().dir);
    std::promise<void> over;
    const StandIn silent(paths(), [waits = over.get_future().share()](daemon::NativeHandle) {
        waits.wait_for(60s);
    });
    EXPECT_THROW((void)daemon::resume_session(paths(), repo("a"), 300ms), core::IoError);
    over.set_value();
}

TEST_F(SessionSurvival, ADaemonMayRefuseTheSession) {
    cache::ensure_private_dir(paths().dir);
    const StandIn later(paths(), [](daemon::NativeHandle client) {
        (void)hear(client);
        EXPECT_TRUE(daemon::write_all(client, "ulsp/1 mismatch 99.0.0 7\n"));
    });
    try {
        (void)daemon::resume_session(paths(), repo("a"), 60s);
        ADD_FAILURE() << "it refused";
    } catch (const core::IoError& e) {
        EXPECT_NE(e.problem().find("99.0.0"), std::string::npos) << e.what();
    }
    EXPECT_EQ(later.came(), 1);
}

} // namespace
