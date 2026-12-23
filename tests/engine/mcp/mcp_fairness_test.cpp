// Per-workspace fair queueing end to end (ADR 0023): the daemon soak's
// isolated probe, in-process and deterministic. A dozen sessions ask a
// workspace whose load never finishes, so each of their calls waits on its
// worker; a session on another, warm workspace must still be answered while
// they wait, and as often as with the pool to itself. Before ADR 0023 the
// waits took every interactive worker and the warm workspace's 1 ms question
// queued behind them until their deadline. What the queue key may cost the I/O
// thread, and what an LSP session is queued under, is tested here too.
#include "../cli/cli_fixture.hpp"
#include "../core/holding_clock.hpp"
#include "../rpc/harness.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/lsp/uri.hpp"
#include "engine/session/front_end.hpp"
#include "engine/watch/null_watcher.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace {

using ulsp::test::CliFixture;
using ulsp::test::spit;
namespace fs = std::filesystem;
namespace core = ulsp::core;
namespace rpc = ulsp::rpc;
namespace session = ulsp::session;

/// What one client was sent, with a bounded wait that fails instead of
/// holding the test until the stuck calls' deadline.
class Replies {
public:
    rpc::Sink sink() {
        return [this](std::string body) {
            {
                const std::scoped_lock lock(mutex_);
                bodies_.push_back(std::move(body));
            }
            arrived_.notify_all();
        };
    }

    /// Reply number `n` (1-based), or "" when it did not arrive within `limit`.
    std::string wait(std::size_t n, std::chrono::seconds limit) {
        std::unique_lock lock(mutex_);
        if (!arrived_.wait_for(lock, limit, [&] { return bodies_.size() >= n; })) {
            return "";
        }
        return bodies_[n - 1];
    }

    std::size_t count() {
        const std::scoped_lock lock(mutex_);
        return bodies_.size();
    }

private:
    std::mutex mutex_;
    std::condition_variable arrived_;
    std::vector<std::string> bodies_;
};

/// A dozen of them: the shortest a correct answer has to beat is the stuck
/// calls' wait, minutes; the longest a loaded box takes for one search is seconds.
constexpr std::chrono::seconds reply_limit{30};

/// Whether `reply` answers a search with the definition of `name`: an error or
/// a "0 matches" may name it too.
bool defines(const std::string& reply, const std::string& name) {
    if (reply.empty()) {
        return false;
    }
    const auto doc = rpc::JsonDoc::parse(reply);
    const auto result = doc.root().field("result");
    return result.present() && !result.require("isError").as_bool() &&
           result.require("content").elements().at(0).require("text").as_string().find(
               " function " + name + " ") != std::string_view::npos;
}

/// One client: its dispatcher on a shared pool, its front-end (declared last:
/// destroyed, and drained, first).
struct Client {
    Client(rpc::Protocol protocol, core::InteractivePool& pool, core::Logger& log,
           const session::FrontEndContext& context, const std::string& initialize)
        : dispatcher(protocol, pool, out.sink(), log),
          front_end(session::make_front_end(dispatcher, context)) {
        send(0, "initialize", initialize);
        const bool mcp = protocol == rpc::Protocol::mcp;
        dispatcher.receive(std::string(R"({"jsonrpc":"2.0","method":")") +
                           (mcp ? "notifications/initialized" : "initialized") + R"("})");
        EXPECT_FALSE(out.wait(1, reply_limit).empty());
    }

    void send(int id, const std::string& method, const std::string& params) {
        dispatcher.receive(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":")" +
                           method + R"(","params":)" + params + "}");
    }

    void search(int id, const std::string& query) {
        send(id, "tools/call", R"({"name":"search","arguments":{"query":")" + query + R"("}})");
    }

    /// Answers so far, `initialize`'s aside.
    int answered() { return static_cast<int>(out.count()) - 1; }

    Replies out;
    rpc::Dispatcher dispatcher;
    std::unique_ptr<ulsp::runner::FrontEnd> front_end;
};

class EngineMcpFairness : public CliFixture {
protected:
    static constexpr std::size_t workers = 4;
    static constexpr int stuck_clients = 12;
    /// Each: as many calls as there are workers, so the stuck calls alone could fill the pool.
    static constexpr int stuck_calls = static_cast<int>(workers);

    EngineMcpFairness() {
        spit(stuck() / "src/a.ts", "export function stuckOne(): number {\n  return 1;\n}\n");
        session::RegistryOptions options;
        options.host.registry = &ulsp::analysis::parse::LanguageRegistry::builtin();
        options.host.clock = &host_clock_;
        options.host.cache_env = cache_env();
        options.host.threads = 2;
        // The stuck workspace's load stops at its watcher until the gate opens.
        options.host.watcher = [this, stuck_root = fs::canonical(stuck())](const fs::path& root) {
            if (root == stuck_root) {
                gate_.enter();
            }
            return std::make_unique<ulsp::watch::NullWatcher>();
        };
        registry_.emplace(std::move(options));
    }

    ~EngineMcpFairness() override {
        gate_.open();
        host_clock_.release();
        clients_.clear();
        registry_.reset();
    }

    EngineMcpFairness(const EngineMcpFairness&) = delete;
    EngineMcpFairness& operator=(const EngineMcpFairness&) = delete;
    EngineMcpFairness(EngineMcpFairness&&) = delete;
    EngineMcpFairness& operator=(EngineMcpFairness&&) = delete;

    fs::path stuck() const { return scratch_.path() / "stuck"; }

    Client& connect(const fs::path& cwd) { return connect(cwd, pool_); }

    Client& connect(const fs::path& cwd, core::InteractivePool& pool) {
        return add(rpc::Protocol::mcp, cwd, pool,
                   R"({"protocolVersion":"2025-06-18","capabilities":{}})");
    }

    /// An LSP client started in `cwd` and initialized on `root`.
    Client& edit(const fs::path& cwd, const fs::path& root) {
        return add(rpc::Protocol::lsp, cwd, pool_,
                   R"({"capabilities":{},"workspaceFolders":[{"name":"w","uri":")" +
                       ulsp::lsp::path_to_uri(root) + R"("}]})");
    }

    core::FakeClock clock_;
    ulsp::test::HoldingClock host_clock_;
    core::Logger log_{ulsp::test::quiet_log(), clock_};
    session::ProcessInfo process_{"runner", 0, clock_.now(), &clock_};
    ulsp::test::Gate gate_; // before the registry: opened before its hosts are joined
    std::optional<session::WorkspaceRegistry> registry_;
    core::InteractivePool pool_{workers};
    core::InteractivePool alone_{workers}; // for a client that shares its workers with nobody
    std::vector<std::unique_ptr<Client>> clients_;

private:
    Client& add(rpc::Protocol protocol, const fs::path& cwd, core::InteractivePool& pool,
                const std::string& initialize) {
        // Longer than the test waits: a stuck call holds on until the gate opens.
        const session::FrontEndContext context{&*registry_, &process_, cwd,
                                               std::chrono::minutes{2}};
        clients_.push_back(std::make_unique<Client>(protocol, pool, log_, context, initialize));
        return *clients_.back();
    }
};

// Counted, not timed: a client of the same warm workspace with a pool to
// itself asks all along, and its answers are the clock. The median, because a
// loaded machine stalls one thread for a hundred answers now and then.
TEST_F(EngineMcpFairness, AWarmWorkspaceIsAnsweredBesideAnotherWorkspacesWaitsAsItIsAlone) {
    constexpr std::size_t answers = 50;
    constexpr int give_up = 20'000; // answers alone, seconds of them
    Client& alone = connect(repo(), alone_);
    Client& beside = connect(repo());
    for (Client* client : {&alone, &beside}) {
        client->search(1, "parseConfig"); // loads it: from here on the workspace is warm
        ASSERT_TRUE(defines(client->out.wait(2, reply_limit), "parseConfig"));
    }
    const std::size_t warm_clients = clients_.size();
    for (int i = 0; i < stuck_clients; ++i) {
        Client& client = connect(stuck());
        for (int call = 1; call <= stuck_calls; ++call) {
            client.search(call, "stuckOne");
        }
    }

    int asked = 1;
    int asked_at = 0;
    std::vector<int> meanwhile; // per answer beside the waits: how many came alone
    for (int round = 1; meanwhile.size() < answers && round <= give_up; ++round) {
        if (beside.answered() == asked) {
            if (asked > 1) { // an error would be quick, and no answer
                const std::string reply =
                    beside.out.wait(static_cast<std::size_t>(asked) + 1, reply_limit);
                ASSERT_TRUE(defines(reply, "parseConfig")) << reply;
                meanwhile.push_back(round - asked_at);
            }
            beside.search(++asked, "parseConfig");
            asked_at = round;
        }
        alone.search(round + 1, "parseConfig");
        const std::string reply = alone.out.wait(static_cast<std::size_t>(round) + 2, reply_limit);
        ASSERT_TRUE(defines(reply, "parseConfig")) << reply;
    }
    ASSERT_EQ(meanwhile.size(), answers)
        << "beside the stuck workspace, for " << give_up << " alone";
    std::ranges::nth_element(meanwhile, meanwhile.begin() + answers / 2);
    EXPECT_LE(meanwhile[answers / 2], 10) << "answers alone for one beside the stuck workspace";
    const std::string last = beside.out.wait(static_cast<std::size_t>(asked) + 1, reply_limit);
    EXPECT_TRUE(defines(last, "parseConfig")) << last;
    for (std::size_t i = warm_clients; i < clients_.size(); ++i) {
        // The probe held: every answer above came while every stuck call still waited.
        EXPECT_EQ(clients_[i]->answered(), 0);
    }

    gate_.open();
    for (std::size_t i = warm_clients; i < clients_.size(); ++i) {
        for (int call = 1; call <= stuck_calls; ++call) {
            const std::string reply =
                clients_[i]->out.wait(static_cast<std::size_t>(call) + 1, reply_limit);
            EXPECT_TRUE(defines(reply, "stuckOne")) << reply;
        }
    }
}

// An editor starts every server in one directory of its own: the roots named
// at `initialize` are what the sessions are about.
TEST_F(EngineMcpFairness, LspSessionsOfOneDirectoryAreQueuedUnderTheRootsTheyInitialized) {
    const std::string settle = R"({"timeoutMs":120000})";
    Client& stuck_editor = edit(scratch_.path(), stuck());
    Client& warm_editor = edit(scratch_.path(), repo());
    for (int call = 1; call <= stuck_calls; ++call) {
        stuck_editor.send(call, "ulsp/settle", settle);
    }
    warm_editor.send(1, "ulsp/settle", settle);
    const std::string answer = warm_editor.out.wait(2, reply_limit);
    EXPECT_NE(answer.find(R"("settled":true)"), std::string::npos)
        << "one editor's requests queued behind another's: " << answer;
    EXPECT_EQ(stuck_editor.answered(), 0);
    gate_.open();
    EXPECT_FALSE(stuck_editor.out.wait(stuck_calls + 1, reply_limit).empty());
}

// The I/O thread serves every connection: a worker that opens a workspace
// holds its session's lock, and routing that session's next call must not wait.
TEST_F(EngineMcpFairness, ACallIsQueuedWhileAWorkerHoldsTheSessionsLock) {
    Client& client = connect(repo());
    host_clock_.hold_next();
    client.search(1, "parseConfig");
    ASSERT_TRUE(host_clock_.holds(reply_limit)) << "no worker opened the workspace";
    std::future<void> io_thread =
        std::async(std::launch::async, [&client] { client.search(2, "parseConfig"); });
    EXPECT_EQ(io_thread.wait_for(reply_limit), std::future_status::ready)
        << "the I/O thread waited for a lock a worker holds";
    host_clock_.release();
    io_thread.wait();
    EXPECT_FALSE(client.out.wait(3, reply_limit).empty());
}

// One session, two repositories: the one whose disk does not answer is opened under no
// lock that a call about the other needs.
TEST_F(EngineMcpFairness, ACallAboutAnotherWorkspaceWaitsForNoneThatOpens) {
    const fs::path other = scratch_.path() / "other";
    spit(other / "src/b.ts", "export function otherOne(): number {\n  return 1;\n}\n");
    Client& client = connect(repo());
    host_clock_.hold_next();
    client.search(1, "parseConfig");
    ASSERT_TRUE(host_clock_.holds(reply_limit)) << "no worker opened the workspace";
    client.send(2, "tools/call",
                R"({"name":"search","arguments":{"query":"otherOne","projectPath":")" +
                    ulsp::core::path_to_utf8(other) + R"("}})");
    const std::string first = client.out.wait(2, reply_limit);
    EXPECT_NE(first.find("otherOne"), std::string::npos) << first;
    host_clock_.release();
    EXPECT_NE(client.out.wait(3, reply_limit).find("parseConfig"), std::string::npos);
}

// An editor that starts on a disk that does not answer: its folder is opened on
// a worker, with no lock another session needs, and its own messages wait there.
TEST_F(EngineMcpFairness, AnEditorOnAStuckDiskIsInitializedAndHoldsUpNoOtherSession) {
    host_clock_.hold_next(); // nothing else reads it before the folder's host is made
    std::future<Client*> io_thread = std::async(std::launch::async, [this] {
        Client& editor = edit(scratch_.path(), stuck());
        editor.send(1, "ulsp/status", "{}");
        return &editor;
    });
    EXPECT_TRUE(host_clock_.holds(reply_limit)) << "nobody opened the folder";
    EXPECT_EQ(io_thread.wait_for(reply_limit), std::future_status::ready)
        << "the I/O thread opened the folder";
    Client& other = connect(repo());
    other.search(1, "parseConfig");
    EXPECT_NE(other.out.wait(2, reply_limit).find("parseConfig"), std::string::npos)
        << "another session waited for the folder";
    std::future<std::size_t> evictions =
        std::async(std::launch::async, [this] { return registry_->tick(); });
    EXPECT_EQ(evictions.wait_for(reply_limit), std::future_status::ready)
        << "the daemon's upkeep, on the I/O thread, waited for the folder";
    host_clock_.release();
    Client& editor = *io_thread.get();
    EXPECT_NE(editor.out.wait(2, reply_limit).find(R"("folders":[{)"), std::string::npos)
        << "the request after `initialize` was handled before the folder was open";
}

TEST_F(EngineMcpFairness, OneRootIsOneQueueHoweverItIsSpelled) {
    const std::string queue = session::queue_of("/a/b");
    for (const char* same : {"/a/b/", "/a//b", "/a/./b", "/a/b/.", "/./a/b//"}) {
        EXPECT_EQ(session::queue_of(same), queue) << same;
    }
    EXPECT_NE(session::queue_of("/a"), queue);
    EXPECT_NE(session::queue_of("/"), session::queue_of("/a"));
}

#if !defined(_WIN32)
// `..` after a symlink is the parent of what it points to: collapsing it by
// its spelling would queue one workspace's calls under another's cap. Windows
// collapses it itself, before it looks at the link.
TEST_F(EngineMcpFairness, AParentOfASymlinkIsNeverQueuedAsTheDirectoryTheLinkIsIn) {
    const fs::path here = scratch_.path() / "a";
    const fs::path there = scratch_.path() / "b";
    fs::create_directories(here);
    fs::create_directories(there / "sub");
    fs::create_directory_symlink(there / "sub", here / "link");
    const fs::path spelled = here / "link" / "..";
    ASSERT_EQ(fs::canonical(spelled), fs::canonical(there));
    EXPECT_NE(session::queue_of(spelled), session::queue_of(here));
}
#endif

} // namespace
