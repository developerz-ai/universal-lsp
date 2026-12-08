// The shared daemon as processes (ADR 0013, plan 101 slice 16): the spawn
// race, version hand-off in both directions, kill -9 recovery, drain and idle
// exit, and two teams of agents on two repos through one daemon.
#include "daemon_fixture.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/cache/usage.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/version.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <atomic>
#include <fstream>
#include <iterator>
#include <set>
#include <thread>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using test::field;

class DaemonProcessTest : public test::DaemonWorld {};

TEST_F(DaemonProcessTest, SixteenShimsStartedAtOnceStartExactlyOneDaemon) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    std::vector<std::unique_ptr<test::Process>> shims;
    shims.reserve(16);
    for (int i = 0; i < 16; ++i) {
        shims.push_back(ulsp({"serve", "--mcp"}, repo("a")));
    }
    std::set<std::string> pids;
    for (auto& shim : shims) {
        test::McpClient client(*shim);
        client.initialize();
        pids.insert(field(client.tool("status"), "pid"));
    }
    EXPECT_EQ(pids.size(), 1U) << "every shim reached the same daemon";
    EXPECT_FALSE(pids.begin()->empty());
    for (auto& shim : shims) {
        shim->close_input();
        EXPECT_EQ(shim->wait(), 0);
    }
    EXPECT_EQ(std::to_string(daemon_pid()), *pids.begin());
}

/// Connects to the daemon socket and says hello as `version`; the reply line.
std::string hello_as(const fs::path& socket, const std::string& version) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    socket.string().copy(static_cast<char*>(address.sun_path), sizeof(address.sun_path) - 1);
    EXPECT_EQ(::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    const std::string line = daemon::encode(daemon::Hello{version, daemon::ClientKind::mcp, "/"});
    EXPECT_EQ(::write(fd, line.data(), line.size()), static_cast<ssize_t>(line.size()));
    std::string reply;
    char c = 0;
    while (::read(fd, &c, 1) == 1 && c != '\n') {
        reply += c;
    }
    ::close(fd);
    return reply;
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
    EXPECT_EQ(old_session.process->wait(), 0);
    EXPECT_TRUE(test::wait_until([&] { return !alive(std::stoi(old_pid)); }))
        << "the old daemon exits once its last session ended";
}

TEST_F(DaemonProcessTest, AShimMeetingAnOldDaemonReplacesItTransparently) {
    // An "old daemon": holds the instance lock and the socket, answers mismatch.
    const fs::path dir = socket().parent_path();
    fs::create_directories(dir);
    fs::permissions(dir, fs::perms::owner_all);
    const std::string id = std::to_string(::getuid());
    const int lock = ::open((dir / (id + ".lock")).c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_EQ(::flock(lock, LOCK_EX), 0);
    const int listener = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    socket().string().copy(static_cast<char*>(address.sun_path), sizeof(address.sun_path) - 1);
    ASSERT_EQ(::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    ASSERT_EQ(::listen(listener, 4), 0);
    std::thread old_daemon([&] {
        const int client = ::accept(listener, nullptr, nullptr);
        char c = 0;
        while (::read(client, &c, 1) == 1 && c != '\n') {
        }
        ::close(listener);
        fs::remove(socket());
        ::close(lock); // hand-off: the successor may start
        const std::string line = daemon::encode(daemon::Reply{false, "0.0.0-old", 1});
        EXPECT_EQ(::write(client, line.data(), line.size()), static_cast<ssize_t>(line.size()));
        ::close(client);
    });
    test::make_chain_repo(repo("a"), "alpha", 3);
    auto session = mcp(repo("a"));
    const std::string status = session.client->tool("status");
    old_daemon.join();
    EXPECT_EQ(field(status, "version"), version_string());
    EXPECT_EQ(field(status, "mode"), "daemon");
    EXPECT_NE(field(status, "pid"), "1");
}

TEST_F(DaemonProcessTest, KillDashNineMidIndexLeavesACacheTheNextDaemonUses) {
    test::make_chain_repo(repo("a"), "alpha", 1500);
    {
        auto session = mcp(repo("a"));
        const std::string first = session.client->tool("search", R"({"query":"alphaFn700"})");
        EXPECT_NE(first.find("alphaFn700"), std::string::npos) << first;
        const pid_t pid = daemon_pid();
        ASSERT_GT(pid, 0);
        ::kill(pid, SIGKILL);
        ASSERT_TRUE(test::wait_until([&] { return !alive(pid); }));
        session.process->close_input();
        session.process->wait();
    }
    auto again = mcp(repo("a")); // respawns
    const std::string settled = again.client->settle();
    EXPECT_TRUE(test::settled(settled)) << settled;
    EXPECT_EQ(field(again.client->tool("status"), "files_done"), "1501");
    again.process->close_input();
    again.process->wait();

    // The batch CLI opens the same checkpoint: consistent, nothing discarded.
    auto cli = ulsp({"search", "alphaFn1499", "--root", repo("a").string()}, repo("a"));
    std::string out;
    while (const auto line = cli->read_line(30s)) {
        out += *line + "\n";
    }
    EXPECT_EQ(cli->wait(), 0) << out;
    EXPECT_NE(out.find("alphaFn1499"), std::string::npos) << out;
}

TEST_F(DaemonProcessTest, SigtermDrainsAndAnIdleDaemonExitsByItself) {
    extra_env_["ULSP_WORKSPACE_GRACE_MS"] = "50";
    extra_env_["ULSP_DAEMON_IDLE_EXIT_MS"] = "200";
    test::make_chain_repo(repo("a"), "alpha", 5);
    {
        auto session = mcp(repo("a"));
        EXPECT_TRUE(test::settled(session.client->settle()));
        const pid_t pid = daemon_pid();
        ASSERT_GT(pid, 0);
        session.process->close_input();
        EXPECT_EQ(session.process->wait(), 0);
        EXPECT_TRUE(test::wait_until([&] { return !alive(pid); }))
            << "no session, workspace evicted after grace: the daemon exits";
        EXPECT_FALSE(fs::exists(socket()));
    }
    extra_env_.clear();
    auto session = mcp(repo("a"));
    EXPECT_EQ(field(session.client->tool("status"), "mode"), "daemon");
    const pid_t pid = daemon_pid();
    ASSERT_EQ(::kill(pid, SIGTERM), 0);
    EXPECT_EQ(session.process->wait(), 0) << "the daemon closed the session";
    EXPECT_TRUE(test::wait_until([&] { return !alive(pid); }));
    EXPECT_FALSE(fs::exists(socket()));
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
                        session.client->tool("symbol", R"({"name":")" + name + R"("})");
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
                                  repo(other).string() + R"("})");
                if (cross.find(other + "Fn3") == std::string::npos) {
                    ++wrong;
                    ADD_FAILURE() << "projectPath " << other << " answered:\n" << cross;
                }
                session.process->close_input();
                EXPECT_EQ(session.process->wait(), 0);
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
    const std::string b = fs::canonical(repo("b")).string();
    // Cold, never initialised: the call alone indexes what it needs (ADR 0015).
    // A loaded machine may cut the first answer short: `partial`, retried.
    std::string text;
    for (int i = 0; i < 10; ++i) {
        text =
            session.client->tool("explore", R"({"query":"betaFn7","projectPath":")" + b + R"("})");
        if (!text.starts_with("status: partial\n")) {
            break;
        }
    }
    EXPECT_TRUE(text.starts_with("status: ok\n")) << text;
    EXPECT_NE(text.find("- `betaFn7` (src/d0/beta_7.ts:4)"), std::string::npos) << text;
    EXPECT_EQ(text.find("alphaFn"), std::string::npos) << "answered from the cwd's repo:\n" << text;
    const std::string status = session.client->tool("status");
    EXPECT_EQ(field(status, "mode"), "daemon");
    EXPECT_NE(status.find("- root: " + b + "\n"), std::string::npos) << status;

    // Federated search from the cwd's workspace reaches the other loaded one.
    const std::string federated =
        session.client->tool("search", R"({"query":"betaFn3","federated":true})");
    EXPECT_NE(federated.find("\n## workspace " + b + "\n"), std::string::npos) << federated;
    EXPECT_NE(federated.find("betaFn3 src/d0/beta_3.ts:4"), std::string::npos) << federated;
    session.process->close_input();
    EXPECT_EQ(session.process->wait(), 0);
}

TEST_F(DaemonProcessTest, LspClientsGetTheirWorkspaceFoldersOnTheFirstRequest) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto shim = ulsp({"serve", "--lsp"}, home());
    const auto frame = [](const std::string& body) {
        return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    };
    const auto read_frame = [&]() -> std::string {
        const auto header = shim->read_until("\r\n\r\n", 30s);
        if (!header) {
            return {};
        }
        const auto length = std::stoul(header->substr(header->find(':') + 1));
        return shim->read_bytes(length, 30s).value_or("");
    };
    const std::string uri = "file://" + repo("a").string();
    shim->write(frame(
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"workspaceFolders":[{"uri":")" +
        uri + R"(","name":"a"}],"capabilities":{}}})"));
    EXPECT_NE(read_frame().find(R"("id":1)"), std::string::npos);
    shim->write(frame(R"({"jsonrpc":"2.0","method":"initialized","params":{}})"));
    shim->write(
        frame(R"({"jsonrpc":"2.0","id":2,"method":"ulsp/settle","params":{"timeoutMs":60000}})"));
    const std::string settled = read_frame();
    EXPECT_NE(settled.find(R"("settled":true)"), std::string::npos) << settled;
    shim->write(frame(R"({"jsonrpc":"2.0","id":3,"method":"ulsp/status","params":{}})"));
    const std::string status = read_frame();
    EXPECT_NE(status.find(R"("state":"ready")"), std::string::npos) << status;
    EXPECT_NE(status.find(R"(  state: warm\n)"), std::string::npos) << status;
    EXPECT_NE(status.find(fs::canonical(repo("a")).string()), std::string::npos) << status;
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
    cache::write_usage(stale, fs::canonical(old_root), *cache::root_identity(old_root),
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
