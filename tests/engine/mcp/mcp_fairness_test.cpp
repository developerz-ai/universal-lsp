// Per-workspace fair queueing end to end (ADR 0023): the daemon soak's
// isolated probe, in-process and deterministic. A dozen sessions ask a
// workspace whose load never finishes, so each of their calls waits on its
// worker; a session on another, warm workspace must still be answered while
// they wait. Before ADR 0023 the waits took every interactive worker and the
// warm workspace's 1 ms question queued behind them until their deadline.
#include "../cli/cli_fixture.hpp"
#include "../rpc/harness.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/session/front_end.hpp"
#include "engine/watch/null_watcher.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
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

private:
    std::mutex mutex_;
    std::condition_variable arrived_;
    std::vector<std::string> bodies_;
};

/// A dozen of them: the shortest a correct answer has to beat is the stuck
/// calls' wait, minutes; the longest a loaded box takes for one search is seconds.
constexpr std::chrono::seconds reply_limit{30};

/// One MCP client: its dispatcher on the shared pool, its front-end (declared
/// last: destroyed, and drained, first).
struct Client {
    Client(core::InteractivePool& pool, core::Logger& log, const session::FrontEndContext& context)
        : dispatcher(rpc::Protocol::mcp, pool, out.sink(), log),
          front_end(session::make_front_end(dispatcher, context)) {
        dispatcher.receive(R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{)"
                           R"("protocolVersion":"2025-06-18","capabilities":{}}})");
        dispatcher.receive(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
        EXPECT_FALSE(out.wait(1, reply_limit).empty());
    }

    void search(int id, const std::string& query) {
        dispatcher.receive(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) +
                           R"(,"method":"tools/call","params":{"name":"search","arguments":)"
                           R"({"query":")" +
                           query + R"("}}})");
    }

    Replies out;
    rpc::Dispatcher dispatcher;
    std::unique_ptr<ulsp::runner::FrontEnd> front_end;
};

/// Opens the gate on the way out, however the test ended: the stuck
/// workspace's host thread must be able to finish before the registry joins it.
class Gate {
public:
    Gate() = default;

    ~Gate() { open(); }

    Gate(const Gate&) = delete;
    Gate& operator=(const Gate&) = delete;
    Gate(Gate&&) = delete;
    Gate& operator=(Gate&&) = delete;

    void open() {
        if (!opened_) {
            opened_ = true;
            open_.set_value();
        }
    }

    void wait() const { waited_.wait(); }

private:
    std::promise<void> open_;
    std::shared_future<void> waited_ = open_.get_future().share();
    bool opened_ = false;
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
        options.host.clock = &clock_;
        options.host.cache_env = cache_env();
        options.host.threads = 2;
        // The stuck workspace's load stops at its watcher until the gate opens.
        options.host.watcher = [this, stuck_root = fs::canonical(stuck())](const fs::path& root) {
            if (root == stuck_root) {
                gate_.wait();
            }
            return std::make_unique<ulsp::watch::NullWatcher>();
        };
        registry_.emplace(std::move(options));
    }

    ~EngineMcpFairness() override {
        gate_.open();
        clients_.clear();
        registry_.reset();
    }

    EngineMcpFairness(const EngineMcpFairness&) = delete;
    EngineMcpFairness& operator=(const EngineMcpFairness&) = delete;
    EngineMcpFairness(EngineMcpFairness&&) = delete;
    EngineMcpFairness& operator=(EngineMcpFairness&&) = delete;

    fs::path stuck() const { return scratch_.path() / "stuck"; }

    Client& connect(const fs::path& cwd) {
        // Longer than the test waits: a stuck call holds on until the gate opens.
        const session::FrontEndContext context{&*registry_, &process_, cwd,
                                               std::chrono::minutes{2}};
        clients_.push_back(std::make_unique<Client>(pool_, log_, context));
        return *clients_.back();
    }

    core::FakeClock clock_;
    core::Logger log_{ulsp::test::quiet_log(), clock_};
    session::ProcessInfo process_{"runner", 0, clock_.now(), &clock_};
    Gate gate_; // before the registry: opened before its hosts are joined
    std::optional<session::WorkspaceRegistry> registry_;
    core::InteractivePool pool_{workers};
    std::vector<std::unique_ptr<Client>> clients_;
};

TEST_F(EngineMcpFairness, AWarmWorkspaceAnswersWhileAnotherWorkspacesCallsWaitForItsLoad) {
    Client& warm = connect(repo());
    warm.search(1, "parseConfig"); // loads it: from here on the workspace is warm
    ASSERT_NE(warm.out.wait(2, reply_limit).find("parseConfig"), std::string::npos);

    for (int i = 0; i < stuck_clients; ++i) {
        Client& client = connect(stuck());
        for (int call = 1; call <= stuck_calls; ++call) {
            client.search(call, "stuckOne");
        }
    }
    warm.search(2, "parseConfig");
    const std::string answer = warm.out.wait(3, reply_limit);
    EXPECT_NE(answer.find("parseConfig"), std::string::npos)
        << "the warm workspace's call queued behind the stuck workspace's waits: " << answer;
    for (std::size_t i = 1; i < clients_.size(); ++i) {
        // The probe held: every stuck call was still waiting for the load.
        EXPECT_EQ(clients_[i]->out.wait(2, std::chrono::seconds{0}), "");
    }

    gate_.open();
    for (std::size_t i = 1; i < clients_.size(); ++i) {
        for (int call = 1; call <= stuck_calls; ++call) {
            const std::string reply =
                clients_[i]->out.wait(static_cast<std::size_t>(call) + 1, reply_limit);
            EXPECT_NE(reply.find("stuckOne"), std::string::npos) << reply;
        }
    }
}

} // namespace
