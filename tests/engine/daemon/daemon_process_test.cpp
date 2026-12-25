// The shared daemon as processes (ADR 0013, plan 101 slice 16): version
// hand-off in both directions, kill -9 recovery, drain and idle exit, and two
// teams of agents on two repos through one daemon (the spawn race:
// spawn_race_test.cpp).
#include "../contract/json_page.hpp"
#include "daemon_fixture.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/cache/usage.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/crash/files.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/lsp/uri.hpp"
#include "engine/mcp/tool_env.hpp"
#include "engine/version.h"

#include <asio/read_until.hpp>
#include <asio/streambuf.hpp>

#if !defined(_WIN32)
#include <sys/resource.h>
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <fstream>
#include <iterator>
#include <regex>
#include <stop_token>
#include <system_error>
#include <thread>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using test::field;
#if !defined(_WIN32)
TEST(DaemonProcess, ProcessPipeFailurePreservesDescriptors) {
    for (int available : {0, 2}) {
        const pid_t child = ::fork();
        ASSERT_GE(child, 0);
        if (child == 0) {
            // UBSan may need a file descriptor to inspect shared library mappings
            // on the first system_error construction.
            const std::system_error warmup(EMFILE, std::system_category(), "pipe");
            (void)warmup;

            struct rlimit limit {};

            if (::getrlimit(RLIMIT_NOFILE, &limit) != 0) {
                ::_exit(10);
            }
            limit.rlim_cur = std::min<rlim_t>(limit.rlim_cur, 128);
            if (::setrlimit(RLIMIT_NOFILE, &limit) != 0) {
                ::_exit(11);
            }
            std::vector<int> held;
            for (int fd = ::open("/dev/null", O_RDONLY); fd >= 0;
                 fd = ::open("/dev/null", O_RDONLY)) {
                held.push_back(fd);
            }
            if (errno != EMFILE || held.size() < 2) {
                ::_exit(12);
            }
            for (int i = 0; i < available; ++i) {
                ::close(held.back());
                held.pop_back();
            }
            const int stdin_flags = ::fcntl(STDIN_FILENO, F_GETFD);
            bool threw = false;
            try {
                ulsp::test::Process process({"/dev/null"}, ".", {});
            } catch (const std::system_error&) {
                threw = true;
            }
            const int after_flags = ::fcntl(STDIN_FILENO, F_GETFD);
            int recovered = 0;
            for (int fd = ::open("/dev/null", O_RDONLY); fd >= 0;
                 fd = ::open("/dev/null", O_RDONLY)) {
                ++recovered;
            }
            ::_exit(threw && stdin_flags == after_flags && recovered == available ? 0 : 13);
        }
        int status = 0;
        ASSERT_EQ(::waitpid(child, &status, 0), child);
        ASSERT_TRUE(WIFEXITED(status));
        EXPECT_EQ(WEXITSTATUS(status), 0) << "available descriptors: " << available;
    }
}

#endif

class DaemonProcessTest : public test::DaemonWorld {};

/// Connects to the daemon socket and says hello as `version`; the reply line.
std::string hello_as(const fs::path& socket, const std::string& version) {
    const auto stream = daemon::connect_local(socket);
    EXPECT_TRUE(stream);
    if (!stream) {
        return {};
    }
    const auto cwd = fs::current_path() / std::string(750, 'p');
    EXPECT_TRUE(daemon::write_all(
        stream->get(), daemon::encode(daemon::Hello{version, daemon::ClientKind::mcp, cwd})));
    return daemon::read_line(stream->get(), daemon::max_handshake_line).value_or("");
}

TEST_F(DaemonProcessTest, AClientOfAnotherVersionMakesTheDaemonHandOffAndDrain) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto old_session = mcp(repo("a"));
    const std::string old_pid = field(old_session.client->tool("status"), "pid");
    const auto reply = daemon::parse_reply(hello_as(socket(), "0.0.0-other"));
    ASSERT_TRUE(reply);
    EXPECT_FALSE(reply.value().ok);
    EXPECT_EQ(std::to_string(reply.value().pid), old_pid);
    // Its own sessions keep working while a successor takes the socket.
    auto fresh = mcp(repo("a"));
    const std::string new_pid = field(fresh.client->tool("status"), "pid");
    EXPECT_NE(new_pid, old_pid);
    EXPECT_EQ(field(old_session.client->tool("status"), "pid"), old_pid);
    old_session.process->close_input();
    EXPECT_EQ(old_session.process->wait(), 0)
        << why_running(*old_session.process, std::stoll(old_pid)); // not the successor
    EXPECT_TRUE(test::wait_until([&] {
        return !alive(static_cast<ProcessId>(std::stoll(old_pid)));
    })) << "the old daemon exits once its last session ended";
}

// A dropped daemon is not the end of an MCP session: the shim reconnects and
// replays the handshake with no client action and no second `initialize` reply.
// See docs/engine/daemon.md (session reconnect on daemon restart/upgrade).
TEST_F(DaemonProcessTest, ASessionSurvivesItsDaemonBeingRestarted) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto session = mcp(repo("a"));
    const auto first = daemon_pid();
    ASSERT_GT(first, 0);
    ASSERT_EQ(field(session.client->tool("status"), "mode"), "daemon");
    ASSERT_TRUE(terminate(first));
    ASSERT_TRUE(test::wait_until([&] { return !alive(first); }));

    // No re-initialize. The bounded call fails if the shim exits instead of
    // reconnecting; a duplicate replayed `initialize` reply would break its id.
    const auto replied =
        session.client->call_raw("tools/call", R"({"name":"status","arguments":{}})", "900", 5s);
    ASSERT_FALSE(replied.empty()) << "the shim did not reconnect: "
                                  << why_running(*session.process, first);
    const auto status = session.client->tool("status");
    EXPECT_EQ(field(status, "mode"), "daemon") << status;
    EXPECT_NE(field(status, "pid"), std::to_string(first)) << status;
    const auto found = session.client->tool("search", R"({"query":"alphaFn3"})");
    EXPECT_NE(found.find("alphaFn3"), std::string::npos) << found;
    EXPECT_TRUE(session.process->running()) << why_running(*session.process);
    session.process->close_input();
    EXPECT_EQ(session.process->wait(), 0) << why_running(*session.process);
}

TEST_F(DaemonProcessTest, AShimMeetingAnOldDaemonReplacesItTransparently) {
    // An "old daemon": holds the instance lock and the socket, answers mismatch.
    cache::ensure_private_dir(paths().dir);
    auto lock = core::FileLock::try_lock(paths().instance_lock);
    ASSERT_TRUE(lock);
    asio::io_context io;
    daemon::Listener listener(io, socket());
    std::optional<transport::NativeStream> peer;
    asio::streambuf hello{daemon::max_handshake_line};
    (void)hello.prepare(daemon::max_handshake_line);
    std::atomic<bool> replied{false};
    listener.start([&](transport::NativeStream client) {
        peer.emplace(std::move(client));
        asio::async_read_until(*peer, hello, '\n', [&](const std::error_code& error, std::size_t) {
            EXPECT_FALSE(error);
            listener.close();
            lock.reset(); // hand-off: the successor may start
            const std::string line = daemon::encode(daemon::Reply{false, "0.0.0-old", 1});
            replied = !error && daemon::write_all(peer->native_handle(), line);
            peer.reset();
        });
    });
    std::jthread old_daemon([&](std::stop_token stop) {
        const std::stop_callback cancel(stop, [&] { io.stop(); });
        io.run();
    });
    test::make_chain_repo(repo("a"), "alpha", 3);
    auto session = mcp(repo("a"));
    const std::string status = session.client->tool("status");
    old_daemon.request_stop();
    old_daemon.join();
    EXPECT_TRUE(replied);
    EXPECT_EQ(field(status, "version"), version_string());
    EXPECT_EQ(field(status, "mode"), "daemon");
    EXPECT_NE(field(status, "pid"), "1");
}

TEST_F(DaemonProcessTest, AnAbruptExitMidIndexLeavesACacheTheNextDaemonUses) {
    test::make_chain_repo(repo("a"), "alpha", 1500);
    {
        auto session = mcp(repo("a"));
        const std::string first = session.client->tool("search", R"({"query":"alphaFn700"})");
        EXPECT_NE(first.find("alphaFn700"), std::string::npos) << first;
        const ProcessId pid = daemon_pid();
        ASSERT_GT(pid, 0);
        ASSERT_TRUE(terminate(pid));
        ASSERT_TRUE(test::wait_until([&] { return !alive(pid); }));
        session.process->close_input();
        session.process->wait();
    }
    auto again = mcp(repo("a")); // respawns
    const std::string settled = again.client->settle();
    EXPECT_TRUE(test::settled(settled)) << settled;
    EXPECT_EQ(field(again.client->tool("status"), "files_done"), "1,501");
    again.process->close_input();
    again.process->wait();

    // Written behind the answer (ADR 0032), at once and with no session left.
    const fs::path index =
        cache::cache_dir_for(repo("a"), {cache().string(), home().string(), cache().string()}) /
        cache::index_file;
    ASSERT_TRUE(test::wait_until([&] { return fs::exists(index); })) << index;
    // The batch CLI opens the same checkpoint: consistent, nothing discarded.
    auto cli = ulsp({"search", "alphaFn1499", "--root", repo("a").string()}, repo("a"));
    std::string out;
    while (const auto line = cli->read_line(30s)) {
        out += *line + "\n";
    }
    EXPECT_EQ(cli->wait(), 0) << out;
    EXPECT_NE(out.find("alphaFn1499"), std::string::npos) << out;
}

#if defined(_WIN32)
TEST_F(DaemonProcessTest, DetachedDaemonDoesNotKeepTheShimWorkingDirectoryOpen) {
    fs::create_directories(repo("disposable"));
    auto session = mcp(repo("disposable"));
    const auto pid = daemon_pid();
    ASSERT_GT(pid, 0);
    session.process->close_input();
    ASSERT_EQ(session.process->wait(10s), 0);
    std::error_code reason;
    fs::rename(repo("disposable"), repo("moved"), reason);
    EXPECT_FALSE(reason) << reason.message();
    EXPECT_TRUE(alive(pid));
}
#endif

TEST_F(DaemonProcessTest, StopDrainsAndAnIdleDaemonExitsByItself) {
    extra_env_["ULSP_WORKSPACE_GRACE"] = "50ms";
    extra_env_["ULSP_DAEMON_IDLE_EXIT"] = "200ms";
    test::make_chain_repo(repo("a"), "alpha", 5);
    {
        auto session = mcp(repo("a"));
        EXPECT_TRUE(test::settled(session.client->settle()));
        const ProcessId pid = daemon_pid();
        ASSERT_GT(pid, 0);
        session.process->close_input();
        EXPECT_EQ(session.process->wait(), 0) << why_running(*session.process);
        EXPECT_TRUE(test::wait_until([&] { return !alive(pid); }))
            << "no session, workspace evicted after grace: the daemon exits";
        EXPECT_FALSE(daemon::connect_local(socket()));
    }
    extra_env_.clear();
    auto session = mcp(repo("a"));
    EXPECT_EQ(field(session.client->tool("status"), "mode"), "daemon");
    const ProcessId pid = daemon_pid();
    const auto stop = ulsp({"daemon", "stop"}, home());
    EXPECT_EQ(stop->read_line(10s), "draining");
    ASSERT_EQ(stop->wait(10s), 0);
    EXPECT_EQ(session.process->wait(), 0) << "the daemon closed the session\n"
                                          << why_running(*session.process);
    EXPECT_TRUE(test::wait_until([&] { return !alive(pid); }));
    EXPECT_FALSE(daemon::connect_local(socket()));
}

// The live halves of docs/engine/cli-json.md (tests/engine/contract/cli_json_test.cpp).
TEST_F(DaemonProcessTest, TheControlCommandsAnswerTheirDocumentedJson) {
    test::JsonPage page(ULSP_CLI_JSON_DOC);
    const auto json = [&](const std::string& command, int exit, bool whole = true) {
        const auto p = ulsp({"daemon", command, "--json"}, home());
        const std::string line = p->read_line(10s).value_or("");
        EXPECT_EQ(p->wait(), exit) << line;
        const auto data = rpc::JsonDoc::parse(line).root().require("data");
        EXPECT_EQ(page.disagreements("daemon " + command, data, whole), std::vector<std::string>{})
            << line;
        return data.require("running").as_bool();
    };
    for (const char* command : {"status", "stats", "stop"}) {
        EXPECT_FALSE(json(command, 1, false)) << command << ": none runs";
    }
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto session = mcp(repo("a"));
    ASSERT_TRUE(test::settled(session.client->settle()));
    const auto crashes = crash::crash_dir(cache() / "ulsp");
    ASSERT_FALSE(core::create_private_directories(crashes));
    std::ofstream(crashes / "crash-1000000001-5.txt") << "ulsp crash 1\nprocess: daemon\n";
    EXPECT_TRUE(json("status", 0));
    EXPECT_EQ(std::ranges::count(page.unseen(), "daemon status: crash"), 0);
    EXPECT_TRUE(json("stats", 0));
    EXPECT_TRUE(json("stop", 0));
    EXPECT_EQ(session.process->wait(), 0) << why_running(*session.process);
}

// A 0.x name that is still set stops the shim itself: not a daemon that refuses it where
// nobody looks. What it says is in core's units_test.
TEST_F(DaemonProcessTest, BadVariablesAreRefusedBeforeADaemonStarts) {
    for (const auto& [name, value] :
         {std::pair<const char*, const char*>{"ULSP_DAEMON_IDLE_EXIT_MS", "60000"},
          {"ULSP_MAX_THREADS", "abc"}}) {
        extra_env_[name] = value;
        const auto shim = ulsp({"serve", "--mcp"}, home());
        EXPECT_EQ(shim->wait(10s), 2) << name;
        EXPECT_FALSE(daemon::connect_local(socket())) << name;
        extra_env_.clear();
    }
}

TEST_F(DaemonProcessTest, AnIdleWorkspaceIsOffloadedAndComesBack) {
    extra_env_["ULSP_WORKSPACE_IDLE"] = "50ms";
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto session = mcp(repo("a"));
    ASSERT_TRUE(test::settled(session.client->settle()));
    const std::string first = session.client->tool("search", R"({"query":"alphaFn3"})");
    const std::regex handle_shape("#[0-9a-f]{6,}");
    std::smatch handle;
    ASSERT_TRUE(std::regex_search(first, handle, handle_shape)) << first;
    const ProcessId pid = daemon_pid();
    const auto evicted = [&] {
        const std::string status = session.client->tool("status");
        return field(status, "state") == "evicted" && field(status, "sessions") == "1";
    };
    ASSERT_TRUE(test::wait_until(evicted)) << session.client->tool("status");

    test::write_file(repo("a") / "src/new.ts", "export function freshOne(): void {}\n");
    // A call bounded by the tool's own deadline may answer `partial`; the next
    // picks up its work (docs/engine/mcp.md). Only wait on the catch-up when the
    // deadline, not the content, cut it short.
    const auto answers = [&](const char* tool, const std::string& args, const char* expected) {
        const auto asked = std::chrono::steady_clock::now();
        const auto found = [&] {
            return session.client->tool(tool, args).find(expected) != std::string::npos;
        };
        return found() || (std::chrono::steady_clock::now() - asked >= mcp::default_deadline &&
                           test::wait_until(found));
    };
    EXPECT_TRUE(answers("search", R"({"query":"freshOne"})", "src/new.ts"));
    ASSERT_TRUE(test::wait_until(evicted));
    EXPECT_TRUE(answers("symbol", R"({"handle":")" + handle.str() + R"("})", "alphaFn3"));
    EXPECT_EQ(daemon_pid(), pid) << "the attached session keeps the daemon up";
    session.process->close_input();
    EXPECT_EQ(session.process->wait(), 0) << why_running(*session.process);
}

TEST_F(DaemonProcessTest, TwoTeamsOnTwoReposGetTheirOwnAnswersWithNoCrossTalk) {
    test::make_chain_repo(repo("alpha"), "alpha", 120);
    test::make_chain_repo(repo("beta"), "beta", 120);
    constexpr int sessions_per_team = 3;
    constexpr int questions = 8;
    std::atomic<int> wrong{0};
    std::atomic<int> answered{0};
    std::vector<std::thread> agents;
    for (const std::string team : {"alpha", "beta"}) {
        const std::string other = team == "alpha" ? "beta" : "alpha";
        for (int s = 0; s < sessions_per_team; ++s) {
            agents.emplace_back([&, team, other, s] {
                auto session = mcp(repo(team));
                for (int q = 0; q < questions; ++q) {
                    const std::string name = team + "Fn" + std::to_string((s * 37 + q * 13) % 120);
                    const std::string text =
                        session.client->tool("symbol", R"({"handle":")" + name + R"("})");
                    if (text.find(name) == std::string::npos ||
                        text.find(other + "Fn") != std::string::npos) {
                        ++wrong;
                        ADD_FAILURE() << team << " asked " << name << ", got:\n" << text;
                    }
                    ++answered;
                }
                // Naming the other repo explicitly routes there.
                const std::string cross = session.client->tool(
                    "search", R"({"query":")" + other + R"(Fn3","projectPath":")" +
                                  repo(other).generic_string() + R"("})");
                if (cross.find(other + "Fn3") == std::string::npos) {
                    ++wrong;
                    ADD_FAILURE() << "projectPath " << other << " answered:\n" << cross;
                }
                session.process->close_input();
                EXPECT_EQ(session.process->wait(), 0) << why_running(*session.process);
            });
        }
    }
    for (auto& agent : agents) {
        agent.join();
    }
    EXPECT_EQ(wrong.load(), 0);
    EXPECT_EQ(answered.load(), 2 * sessions_per_team * questions);
    auto observer = mcp(repo("alpha"));
    const std::string status = observer.client->tool("status");
    EXPECT_EQ(field(status, "workspaces"), "2") << status;
}

TEST_F(DaemonProcessTest, ADaemonSessionExploresTheRepositoryItsProjectPathNames) {
    test::make_chain_repo(repo("a"), "alpha", 20);
    test::make_chain_repo(repo("b"), "beta", 20);
    auto session = mcp(repo("a"));
    const auto b = fs::canonical(repo("b"));
    // Cold, never initialised: the call alone indexes what it needs (ADR 0015).
    // A loaded machine may cut the first answer short: `partial`, retried.
    std::string text;
    for (int i = 0; i < 10; ++i) {
        text = session.client->tool("explore", R"({"query":"betaFn7","projectPath":")" +
                                                   b.generic_string() + R"("})");
        if (!text.starts_with("status: partial\n")) {
            break;
        }
    }
    EXPECT_TRUE(text.starts_with("status: ok\n")) << text;
    EXPECT_NE(text.find("- `betaFn7` (src/d0/beta_7.ts:4)"), std::string::npos) << text;
    EXPECT_EQ(text.find("alphaFn"), std::string::npos) << "answered from the cwd's repo:\n" << text;
    const std::string status = session.client->tool("status");
    EXPECT_EQ(field(status, "mode"), "daemon");
    EXPECT_NE(status.find("- root: " + b.string() + "\n"), std::string::npos) << status;

    // Federated search from the cwd's workspace reaches the other loaded one.
    const std::string federated =
        session.client->tool("search", R"({"query":"betaFn3","federated":true})");
    EXPECT_NE(federated.find("\n## workspace " + b.string() + "\n"), std::string::npos)
        << federated;
    EXPECT_NE(federated.find("betaFn3 src/d0/beta_3.ts:4"), std::string::npos) << federated;
    session.process->close_input();
    EXPECT_EQ(session.process->wait(), 0) << why_running(*session.process);
}

TEST_F(DaemonProcessTest, LspClientsGetTheirWorkspaceFoldersOnTheFirstRequest) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto shim = ulsp({"serve", "--lsp"}, home());
    const auto frame = [](const std::string& body) {
        return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    };
    const auto read_frame = [&]() -> std::string {
        const auto header = shim->read_until("\r\n\r\n", 30s);
        const auto length = header ? std::stoul(header->substr(header->find(':') + 1)) : 0;
        return header ? shim->read_bytes(length, 30s).value_or("") : std::string();
    };
    const auto uri = lsp::path_to_uri(repo("a"));
    const auto init =
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"capabilities":{},"workspaceFolders":[{"name":"a","uri":")" +
        uri + R"("}]}})";
    shim->write(frame(init));
    EXPECT_NE(read_frame().find(R"("id":1)"), std::string::npos);
    shim->write(frame(R"({"jsonrpc":"2.0","method":"initialized","params":{}})"));
    // Under read_frame's 30 s: a slow settle answers `settled: false` itself.
    shim->write(
        frame(R"({"jsonrpc":"2.0","id":2,"method":"ulsp/settle","params":{"timeoutMs":20000}})"));
    EXPECT_NE(read_frame().find(R"("settled":true)"), std::string::npos);
    shim->write(frame(R"({"jsonrpc":"2.0","id":3,"method":"ulsp/status","params":{}})"));
    const std::string status = read_frame();
    EXPECT_NE(status.find(R"("state":"ready")"), std::string::npos) << status;
    EXPECT_NE(status.find(R"(  state: warm\n)"), std::string::npos) << status;
    EXPECT_NE(status.find(fs::canonical(repo("a")).generic_string()), std::string::npos) << status;
    shim->write(frame(R"({"jsonrpc":"2.0","id":4,"method":"shutdown"})"));
    read_frame();
    shim->write(frame(R"({"jsonrpc":"2.0","method":"exit"})"));
    EXPECT_EQ(shim->wait(), 0);
}

TEST_F(DaemonProcessTest, ADaemonSweepsUnusedCachesWhenItStarts) {
    const fs::path old_root = repo("old");
    fs::create_directories(old_root);
    const cache::CacheEnv env{cache().string(), home().string(), std::nullopt};
    const fs::path stale = cache::cache_dir_for(old_root, env);
    cache::ensure_private_dir(stale);
    const auto identity = cache::root_identity(old_root);
    cache::write_usage(stale, fs::canonical(old_root), *identity,
                       std::chrono::system_clock::now() - std::chrono::days{30});
    test::make_chain_repo(repo("a"), "alpha", 2);
    const auto session = mcp(repo("a"));
    EXPECT_TRUE(test::wait_until([&] { return !fs::exists(stale); }))
        << "the daemon's start-up sweep removes it";
    EXPECT_TRUE(fs::exists(cache::cache_base(env) / cache::sweep_stamp_file));
    EXPECT_TRUE(fs::exists(old_root)) << "a sweep deletes caches, never workspaces";
    // The sweep is off the start-up path: the daemon listened before it began.
    std::string log;
    EXPECT_TRUE(test::wait_until([&] {
        std::ifstream in(cache::cache_base(env) / "daemon.log");
        log.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return log.find("cache sweep: removed") != std::string::npos;
    }));
    const auto listening = log.find("listening on");
    ASSERT_NE(listening, std::string::npos) << log;
    EXPECT_LT(listening, log.find("cache sweep")) << log;
}

TEST_F(DaemonProcessTest, AMalformedCacheTtlIsAUsageError) {
    extra_env_["ULSP_CACHE_TTL"] = "a week";
    EXPECT_EQ(ulsp({"daemon", "run"}, home())->wait(), 2);
}

} // namespace
