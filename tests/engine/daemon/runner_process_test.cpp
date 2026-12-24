// Runner mode as processes (ADR 0013, 0015): many `serve --mcp --no-daemon`
// processes on shared caches elect one writer per repository and hand
// writing over when it dies; a runner creates no file outside the cache.
#include "daemon_fixture.hpp"
#include "engine/transport/framing.hpp"

#if defined(__linux__)
#include <sys/inotify.h>
#endif

#include <array>
#include <cstring>
#include <map>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using test::field;

class RunnerProcessTest : public test::DaemonWorld {};

/// The `cache_role` this runner's status reports for its workspace.
std::string role_of(test::McpClient& client) {
    return field(client.tool("status"), "cache_role");
}

TEST_F(RunnerProcessTest, ManyRunnersOnTwoReposElectOneWriterEachAndHandOver) {
    test::make_chain_repo(repo("a"), "alpha", 80);
    test::make_chain_repo(repo("b"), "beta", 80);
    std::vector<Session> on_a;
    std::vector<Session> on_b;
    on_a.reserve(4);
    on_b.reserve(2);
    for (int i = 0; i < 4; ++i) {
        on_a.push_back(mcp(repo("a"), true));
    }
    for (int i = 0; i < 2; ++i) {
        on_b.push_back(mcp(repo("b"), true));
    }
    const auto ask = [](Session& s, const std::string& prefix) {
        const std::string text = s.client->tool("symbol", R"({"handle":")" + prefix + R"(Fn42"})");
        EXPECT_NE(text.find(prefix + "Fn42"), std::string::npos) << text;
    };
    for (auto& s : on_a) {
        ask(s, "alpha");
    }
    for (auto& s : on_b) {
        ask(s, "beta");
    }
    const auto writers = [&](std::vector<Session>& group) {
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < group.size(); ++i) {
            if (group[i].process->running() && role_of(*group[i].client) == "writer") {
                out.push_back(i);
            }
        }
        return out;
    };
    const auto a_writers = writers(on_a);
    ASSERT_EQ(a_writers.size(), 1U) << "exactly one writer per cache directory";
    EXPECT_EQ(writers(on_b).size(), 1U);

    // The writer settles and checkpoints; every reader picks the checkpoint up.
    EXPECT_TRUE(test::settled(on_a[a_writers[0]].client->settle()));
    for (auto& s : on_a) {
        EXPECT_TRUE(test::wait_until([&] {
            return field(s.client->tool("status"), "files_pending") == "0";
        })) << "a reader reloads the writer's checkpoint";
    }

    // Kill the writer abruptly: one reader takes over, never two.
    ASSERT_TRUE(terminate(on_a[a_writers[0]].process->pid()));
    on_a[a_writers[0]].process->wait();
    EXPECT_TRUE(test::wait_until([&] { return writers(on_a).size() == 1; }))
        << "a reader took the writer lock";
    EXPECT_EQ(writers(on_a).size(), 1U);
    for (auto& s : on_a) {
        if (s.process->running()) {
            ask(s, "alpha");
        }
    }
}

TEST_F(RunnerProcessTest, LspExitStopsWhileTheClientKeepsStdinOpen) {
    std::filesystem::create_directories(repo("a"));
    const auto session = ulsp({"serve", "--lsp", "--no-daemon"}, repo("a"));
    session->write(transport::encode_frame(transport::Framing::content_length,
                                           R"({"jsonrpc":"2.0","method":"exit"})"));
    EXPECT_EQ(session->wait(10s), 1) << "LSP exit without shutdown has exit code 1";
}

#if defined(_WIN32)
void expect_frame_on_overlapped_stdio(test::Process& client) {
    // JSON allows leading whitespace. Send one 96 KiB message to force a
    // partial ReadFile while preserving the exact ordinary MCP request.
    client.write(
        std::string(96 * 1024, ' ') +
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{}}})"
        "\n");
    const auto response = client.read_line(10s);
    ASSERT_TRUE(response);
    EXPECT_NE(response->find(R"("protocolVersion")"), std::string::npos) << *response;
    client.close_input();
    EXPECT_EQ(client.wait(10s), 0);
}

TEST_F(RunnerProcessTest, RunnerOverlappedStdioDeliversLargeMessages) {
    fs::create_directories(repo("a"));
    test::Process client({ULSP_BINARY, "serve", "--mcp", "--no-daemon"}, repo("a"), env(),
                         test::ChildStdio::overlapped_messages);
    expect_frame_on_overlapped_stdio(client);
}

TEST_F(RunnerProcessTest, DaemonShimOverlappedStdioDeliversLargeMessages) {
    fs::create_directories(repo("a"));
    test::Process client({ULSP_BINARY, "serve", "--mcp"}, repo("a"), env(),
                         test::ChildStdio::overlapped_messages);
    expect_frame_on_overlapped_stdio(client);
}

TEST_F(RunnerProcessTest, LspExitBoundsTheDrainWhenTheClientStopsReading) {
    fs::create_directories(repo("a"));
    const auto session = ulsp({"serve", "--lsp", "--no-daemon"}, repo("a"));
    const auto invalid =
        transport::encode_frame(transport::Framing::content_length,
                                R"({"jsonrpc":"2.0","id":1,"method":"ulsp/unrecognized"})");
    std::string requests;
    for (int i = 0; i < 4096; ++i) {
        requests += invalid;
    }
    requests += transport::encode_frame(transport::Framing::content_length,
                                        R"({"jsonrpc":"2.0","method":"exit"})");
    session->write(requests);
    EXPECT_EQ(session->wait(10s), 1);
}
#endif

#if defined(__linux__) // This test deliberately uses an inotify watch.
/// Every directory under `root`, except `skip` and what is under it.
std::vector<fs::path> directories(const fs::path& root, const fs::path& skip) {
    std::vector<fs::path> out = {root};
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator();
         ++it) {
        if (it->path() == skip) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory()) {
            out.push_back(it->path());
        }
    }
    return out;
}

TEST_F(RunnerProcessTest, RunnerModeCreatesNoFileOutsideTheCacheDirectory) {
    test::make_chain_repo(repo("a"), "alpha", 30);
    fs::create_directories(cache());
    const int watch = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    ASSERT_GE(watch, 0);
    std::map<int, fs::path> watched;
    for (const fs::path& root : {home(), repo("a"), runtime_}) {
        for (const fs::path& dir : directories(root, cache())) {
            const int wd =
                ::inotify_add_watch(watch, dir.c_str(), IN_CREATE | IN_MOVED_TO | IN_CLOSE_WRITE);
            ASSERT_GE(wd, 0) << dir;
            watched[wd] = dir;
        }
    }
    {
        auto session = mcp(repo("a"), true);
        EXPECT_NE(session.client->tool("search", R"({"query":"alphaFn7"})").find("alphaFn7"),
                  std::string::npos);
        EXPECT_TRUE(test::settled(session.client->settle()));
        session.process->close_input();
        EXPECT_EQ(session.process->wait(), 0);
    }
    std::vector<std::string> created;
    std::array<char, 8192> events{};
    for (;;) {
        const ssize_t got = ::read(watch, events.data(), events.size());
        if (got <= 0) {
            break;
        }
        for (ssize_t at = 0; at < got;) {
            inotify_event event{};
            std::memcpy(&event, events.data() + at, sizeof(event));
            const std::string name =
                event.len > 0 ? std::string(events.data() + at + sizeof(event)) : std::string();
            if (watched[event.wd] != home() || name != "cache") {
                created.push_back((watched[event.wd] / name).string());
            }
            at += static_cast<ssize_t>(sizeof(event) + event.len);
        }
    }
    ::close(watch);
    EXPECT_TRUE(created.empty()) << "outside the cache: " << created.front();
    EXPECT_FALSE(fs::exists(repo("a") / ".ulsp")) << "only CLI verbs write the marker";
    EXPECT_TRUE(fs::exists(cache() / "ulsp"));
}

#endif

} // namespace
