// Idle offload (docs/engine/daemon.md, "Idle offload"): a workspace no client
// request named for `RegistryOptions::idle` drops its heap, its threads and its
// watch while its sessions stay attached; the next request reloads it from the
// cache, caught up with the disk. The clock is a fake: an hour passes when the
// test says so.
#include "../core/temp_dir.hpp"
#include "../workspace/rescan_watcher.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using session::HostState;

constexpr auto deadline = 60s;

/// Holds the host thread inside its next watcher poll while closed: what a test
/// queues behind it runs in exactly the order it was queued.
class Gate {
public:
    /// After `more` passes, from now on.
    void close(int more = 0) {
        const std::scoped_lock lock(mutex_);
        open_ = false;
        more_ = more;
        held_ = false;
    }

    void open() {
        {
            const std::scoped_lock lock(mutex_);
            open_ = true;
        }
        changed_.notify_all();
    }

    void pass() {
        std::unique_lock lock(mutex_);
        if (more_ > 0) {
            --more_;
            return;
        }
        held_ = !open_;
        changed_.notify_all();
        EXPECT_TRUE(changed_.wait_for(lock, deadline, [this] { return open_; }));
    }

    /// The host thread arrived and waits.
    bool holds() {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, deadline, [this] { return held_; });
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool open_ = true;
    bool held_ = false;
    int more_ = 0;
};

/// Reports nothing, like NullWatcher; counts itself while it lives.
class GatedWatcher final : public watch::Watcher {
public:
    GatedWatcher(std::shared_ptr<Gate> gate, std::shared_ptr<Gate> leaving,
                 std::shared_ptr<std::atomic<int>> live)
        : gate_(std::move(gate)), leaving_(std::move(leaving)), live_(std::move(live)) {
        live_->fetch_add(1);
    }

    ~GatedWatcher() override {
        leaving_->pass(); // the workspace is being unloaded
        live_->fetch_sub(1);
    }

    GatedWatcher(const GatedWatcher&) = delete;
    GatedWatcher& operator=(const GatedWatcher&) = delete;
    GatedWatcher(GatedWatcher&&) = delete;
    GatedWatcher& operator=(GatedWatcher&&) = delete;

    watch::AddResult add_directory(std::string_view /*dir*/) override {
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/,
              std::vector<watch::WatchEvent>& /*out*/) override {
        gate_->pass();
    }

private:
    std::shared_ptr<Gate> gate_;
    std::shared_ptr<Gate> leaving_;
    std::shared_ptr<std::atomic<int>> live_;
};

class OffloadTest : public testing::Test {
protected:
    fs::path repo(const std::string& name) const { return scratch_.path() / name; }

    session::RegistryOptions options() {
        session::RegistryOptions o;
        o.host.registry = &analysis::parse::LanguageRegistry::builtin();
        o.host.clock = &clock_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.watcher = [this](const fs::path&) {
            loads_.fetch_add(1);
            return std::make_unique<GatedWatcher>(gate_, leaving_, watchers_);
        };
        o.host.threads = 2;
        o.host.tick = 5ms;
        return o;
    }

    static bool finds(const indexer::SnapshotPtr& snap, const std::string& name) {
        return snap != nullptr && !indexer::resolve_symbol(*snap, name).empty();
    }

    static std::string handle_of(const indexer::IndexSnapshot& snap, const std::string& name) {
        const auto rows = indexer::resolve_symbol(snap, name);
        return rows.empty() ? "" : indexer::symbol_handle(snap, rows.front());
    }

    std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();
    std::shared_ptr<Gate> leaving_ = std::make_shared<Gate>();
    std::shared_ptr<std::atomic<int>> watchers_ = std::make_shared<std::atomic<int>>(0);
    std::atomic<int> loads_{0};
    core::FakeClock clock_;
    test::TempDir scratch_;
};

TEST_F(OffloadTest, AnHourWithoutARequestUnloadsAWorkspaceWhoseSessionsStay) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    test::make_chain_repo(repo("b"), "beta", 5);
    session::WorkspaceRegistry registry(options());
    EXPECT_EQ(registry.options().idle, 1h) << "the default";
    const session::Lease a = registry.acquire(repo("a"));
    const session::Lease b = registry.acquire(repo("b"));
    ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
    ASSERT_FALSE(b.host().settle({}, deadline).timed_out);

    clock_.advance(59min);
    EXPECT_EQ(registry.tick(true), 0U);
    ASSERT_TRUE(b.host().prepare({}, {}, deadline).snapshot); // only b is in use
    clock_.advance(1min);
    EXPECT_EQ(registry.tick(true), 1U);
    EXPECT_EQ(a.host().state(), HostState::evicted);
    EXPECT_EQ(a.host().memory_bytes(), 0U);
    EXPECT_FALSE(a.host().has_thread());
    EXPECT_EQ(a.host().latest(), nullptr);
    EXPECT_EQ(a.host().sessions(), 1U) << "the session stays attached";
    EXPECT_TRUE(b.host().loaded());
    EXPECT_EQ(watchers_->load(), 1) << "a's watch went with it";
    EXPECT_FALSE(registry.idle()) << "attached sessions keep the process up";
}

// An agent makes a worktree for each task and removes it: after weeks `status` listed hundreds that
// were gone, and each that had been edited held its log open.
TEST_F(OffloadTest, AWorkspaceThatNobodyHasHadForADayIsForgotten) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    test::make_chain_repo(repo("b"), "beta", 5);
    session::WorkspaceRegistry registry(options());
    const session::Lease attached = registry.acquire(repo("b"));
    ASSERT_FALSE(attached.host().settle({}, deadline).timed_out);
    {
        const session::Lease a = registry.acquire(repo("a"));
        ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
        a.host().audit("an edit");
    }
    clock_.advance(1h);
    EXPECT_EQ(registry.tick(true), 2U);
    EXPECT_EQ(registry.hosts().size(), 2U) << "evicted, and still listed";

    clock_.advance(22h);
    registry.tick(true);
    EXPECT_EQ(registry.hosts().size(), 2U);
    {
        const auto held = registry.find(repo("a"));
        clock_.advance(2h);
        registry.tick(true);
        EXPECT_EQ(registry.hosts().size(), 2U) << "somebody has it in hand";
    }
    registry.tick(true);
    ASSERT_EQ(registry.hosts().size(), 1U);
    EXPECT_EQ(registry.hosts().front()->root(), attached.host().root()) << "a session has it";
    EXPECT_EQ(registry.unloads(), 2U) << "the daemon looks whether it grew";

    const session::Lease again = registry.acquire(repo("a"));
    EXPECT_TRUE(finds(again.host().settle({}, deadline).snapshot, "alphaFn3"));
}

TEST_F(OffloadTest, TheNextRequestAnswersWithWhatChangedOnDiskMeanwhile) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    session::WorkspaceRegistry registry(options());
    const session::Lease a = registry.acquire(repo("a"));
    const auto before = a.host().settle({}, deadline);
    const std::string kept = handle_of(*before.snapshot, "alphaFn3");
    const std::string gone = handle_of(*before.snapshot, "alphaFn4");
    ASSERT_FALSE(kept.empty());
    ASSERT_FALSE(gone.empty());

    clock_.advance(1h);
    ASSERT_EQ(registry.tick(true), 1U);
    test::write_file(repo("a") / "src/d0/alpha_4.ts", "export function renamedFn(): void {}\n");
    test::write_file(repo("a") / "src/new.ts", "export function freshOne(): void {}\n");
    fs::remove(repo("a") / "src/d0/alpha_0.ts");

    const auto after = a.host().prepare({{}, "freshOne"}, {}, deadline);
    ASSERT_FALSE(after.timed_out);
    EXPECT_TRUE(finds(after.snapshot, "freshOne"));
    EXPECT_TRUE(finds(after.snapshot, "renamedFn"));
    EXPECT_FALSE(finds(after.snapshot, "alphaFn4"));
    EXPECT_FALSE(finds(after.snapshot, "alphaFn0"));
    EXPECT_EQ(after.snapshot->status().pending, 0U);
    // Handles from before: the same symbol, or nothing — never another one.
    const auto rows = indexer::resolve_symbol(*after.snapshot, kept);
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_EQ(after.snapshot->symbols().name(rows.front()), "alphaFn3");
    EXPECT_FALSE(finds(after.snapshot, gone));
}

TEST_F(OffloadTest, OnlyRequestsCountAsUse) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    session::WorkspaceRegistry registry(options());
    const session::Lease a = registry.acquire(repo("a"));
    ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
    clock_.advance(1h);
    // An editor's watched-files hint, a closed document, a federated question
    // from another repository, the status tool: none is this project at work.
    a.host().integrate_disk();
    a.host().set_interactive("src/d0/alpha_0.ts", false);
    ASSERT_TRUE(a.host().prepare_if_loaded({}, {}, deadline).snapshot);
    (void)a.host().status();
    EXPECT_EQ(registry.tick(true), 1U);
    EXPECT_EQ(a.host().state(), HostState::evicted);

    // And none of them brings it back; the hint does not even start a thread.
    a.host().integrate_disk();
    EXPECT_FALSE(a.host().has_thread());
    a.host().set_interactive("src/d0/alpha_1.ts", true);
    EXPECT_FALSE(a.host().prepare_if_loaded({}, {}, deadline).snapshot);
    a.host().reap(true);
    EXPECT_FALSE(a.host().has_thread());
    EXPECT_EQ(a.host().state(), HostState::evicted);
    EXPECT_EQ(loads_.load(), 1);
}

// The deadline passes while a request is on its way: whichever the host thread
// meets first, the request is answered and the workspace stays loaded.
TEST_F(OffloadTest, ARequestThatArrivesAfterTheDecisionCallsTheUnloadOff) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    session::WorkspaceRegistry registry(options());
    const session::Lease a = registry.acquire(repo("a"));
    ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
    gate_->close();
    ASSERT_TRUE(gate_->holds());
    clock_.advance(1h);
    EXPECT_EQ(registry.tick(), 1U); // decided; queued behind the held thread
    auto request = std::async(std::launch::async,
                              [&] { return a.host().prepare({{}, "alphaFn3"}, {}, deadline); });
    EXPECT_TRUE(test::wait_until([&] { return a.host().last_used() == clock_.now(); }));
    gate_->open();
    EXPECT_TRUE(finds(request.get().snapshot, "alphaFn3"));
    ASSERT_TRUE(a.host().prepare({}, {}, deadline).snapshot);
    EXPECT_EQ(loads_.load(), 1) << "never unloaded: nothing had to be reloaded";
    EXPECT_EQ(registry.tick(true), 0U);
}

// Past the decision, the heap already going: the edit still brings it back.
TEST_F(OffloadTest, AnEditDuringTheUnloadReloads) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    session::WorkspaceRegistry registry(options());
    const session::Lease a = registry.acquire(repo("a"));
    ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
    clock_.advance(1h);
    leaving_->close();
    EXPECT_EQ(registry.tick(), 1U);
    ASSERT_TRUE(leaving_->holds());
    a.host().wake();
    leaving_->open();
    EXPECT_TRUE(test::wait_until([&] { return loads_.load() == 2 && a.host().loaded(); }));
}

// Evicted for memory while the host was busy: the edit comes before the eviction
// starts, and still brings the workspace back after it.
TEST_F(OffloadTest, AnEditBehindAQueuedEvictionReloads) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    session::WorkspaceRegistry registry(options());
    const session::Lease a = registry.acquire(repo("a"));
    ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
    gate_->close();
    ASSERT_TRUE(gate_->holds());
    auto evicted = a.host().evict();
    a.host().wake();
    gate_->open();
    ASSERT_EQ(evicted.wait_for(deadline), std::future_status::ready);
    EXPECT_TRUE(test::wait_until([&] { return loads_.load() == 2 && a.host().loaded(); }));
}

// A reload slower than the answer deadline: no answer before the disk is walked
// (MCP: retry), then the cached state marked as cut short (MCP: `partial`,
// mcp_conformance_test.cpp), then the caught-up one.
TEST_F(OffloadTest, AReloadPastTheDeadlineAnswersFromTheCache) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    session::WorkspaceRegistry registry(options());
    const session::Lease a = registry.acquire(repo("a"));
    ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
    const auto cut_at = [&](int polls) {
        clock_.advance(1h);
        EXPECT_EQ(registry.tick(true), 1U);
        gate_->close(polls);
        auto asked = std::async(std::launch::async,
                                [&] { return a.host().prepare({{}, "freshOne"}, {}, 2s); });
        EXPECT_TRUE(gate_->holds());
        auto answer = asked.get();
        gate_->open();
        return answer;
    };
    const auto early = cut_at(0);
    EXPECT_TRUE(early.timed_out);
    EXPECT_FALSE(early.snapshot) << "the disk is not walked yet: nothing to answer from";
    ASSERT_TRUE(a.host().prepare({}, {}, deadline).snapshot);

    test::write_file(repo("a") / "src/new.ts", "export function freshOne(): void {}\n");
    const auto cut = cut_at(2); // past the walk: held as it catches up
    EXPECT_TRUE(cut.timed_out);
    EXPECT_TRUE(finds(cut.snapshot, "alphaFn3"));
    EXPECT_FALSE(finds(cut.snapshot, "freshOne"));
    EXPECT_TRUE(finds(a.host().prepare({{}, "freshOne"}, {}, deadline).snapshot, "freshOne"));
}

TEST_F(OffloadTest, TheHourCountsFromTheEndOfTheLastRequest) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    session::WorkspaceRegistry registry(options());
    const session::Lease a = registry.acquire(repo("a"));
    ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
    gate_->close();
    ASSERT_TRUE(gate_->holds());
    // Queued behind the held thread: still in flight at the deadline.
    EXPECT_TRUE(a.host().settle({}, 20ms).timed_out);
    clock_.advance(1h);
    EXPECT_EQ(registry.tick(), 1U);
    gate_->open();
    EXPECT_TRUE(test::wait_until([&] { return a.host().last_used() == clock_.now(); }));
    EXPECT_EQ(registry.tick(true), 0U);
    EXPECT_TRUE(a.host().loaded());
    EXPECT_EQ(loads_.load(), 1);
}

TEST_F(OffloadTest, TheShorterOfGraceAndIdleAppliesOnceNoSessionIsLeft) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto o = options();
    o.idle = 5min; // under the 10 minute grace
    session::WorkspaceRegistry registry(o);
    {
        const session::Lease a = registry.acquire(repo("a"));
        ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
    }
    clock_.advance(5min);
    EXPECT_EQ(registry.tick(true), 1U);
    EXPECT_TRUE(registry.idle());
}

// Two processes on one cache: the reader's own epochs run ahead of the
// writer's checkpoint. Reloaded from that checkpoint, the reader must not hand
// out again a number its sessions already hold for another state of the code.
TEST_F(OffloadTest, AnEpochHeldFromBeforeNeverNamesAnotherState) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    std::atomic<std::uint64_t> writer_looks{0};
    std::atomic<std::uint64_t> reader_looks{0};
    const auto looking = [this](const std::atomic<std::uint64_t>& looks) {
        auto o = options();
        o.host.watcher = [&looks](const fs::path&) {
            return std::make_unique<test::RescanWatcher>(looks);
        };
        return o;
    };
    auto writers = std::make_unique<session::WorkspaceRegistry>(looking(writer_looks));
    session::WorkspaceRegistry readers(looking(reader_looks));
    auto writer = std::make_unique<session::Lease>(writers->acquire(repo("a")));
    ASSERT_FALSE(writer->host().settle({}, deadline).timed_out);
    ASSERT_TRUE(test::wait_until([&] { // its checkpoint: what the reader starts from
        return fs::exists(fs::path(writer->host().status().cache_dir) / "index.ulix");
    }));
    const session::Lease reader = readers.acquire(repo("a"));
    ASSERT_TRUE(reader.host().prepare({}, {}, deadline).snapshot);
    ASSERT_EQ(reader.host().status().role, session::CacheRole::reader);

    test::write_file(repo("a") / "src/one.ts", "export function one(): void {}\n");
    ++reader_looks;
    const auto ahead = reader.host().settle({}, deadline).snapshot;
    ASSERT_TRUE(finds(ahead, "one"));
    const auto held = ahead->status().epoch;
    clock_.advance(1h);
    ASSERT_EQ(readers.tick(true), 1U);
    test::write_file(repo("a") / "src/two.ts", "export function two(): void {}\n");
    ++writer_looks; // one batch of both files: one epoch, as the reader's of the first alone
    ASSERT_EQ(writer->host().settle({}, deadline).snapshot->status().epoch, held)
        << "the collision this test is about";
    writer.reset();
    writers.reset(); // checkpoints

    const auto back = reader.host().prepare({}, {}, deadline).snapshot;
    ASSERT_TRUE(finds(back, "two"));
    EXPECT_GT(back->status().epoch, held);
    EXPECT_FALSE(reader.host().changes().since(held, back->status().epoch))
        << "the history restarted: no answer, never `nothing changed`";
}

} // namespace
