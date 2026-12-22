// Bulk indexing is capped across a process (engine/session/index_slots.hpp):
// the slots themselves, then hosts that share them. The tests take slots out of
// the registry's own set, so "every slot is busy" is a fact, not a race.
#include "../core/temp_dir.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/null_watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using session::IndexSlots;

constexpr auto deadline = 60s;

std::chrono::steady_clock::time_point soon() {
    return std::chrono::steady_clock::now() + deadline;
}

TEST(IndexSlots, TheBackgroundGetsAtMostCount) {
    IndexSlots slots(2);
    auto one = slots.try_take();
    auto two = slots.try_take();
    ASSERT_TRUE(one && two);
    EXPECT_FALSE(slots.try_take());
    one.reset();
    EXPECT_TRUE(slots.try_take());
    EXPECT_THROW(IndexSlots(0), core::ConfigError);
}

TEST(IndexSlots, ARequestGoesBeforeTheBackgroundAndRequestsInOrder) {
    IndexSlots slots(1);
    auto busy = slots.try_take();
    ASSERT_TRUE(busy);
    EXPECT_FALSE(slots.wanted());
    std::mutex mutex;
    std::vector<int> order;
    std::vector<std::jthread> requests;
    for (int i = 0; i < 4; ++i) {
        std::promise<void> asking;
        requests.emplace_back([&, i](const std::stop_token& stop) {
            asking.set_value();
            const auto slot = slots.take(stop, soon());
            const std::scoped_lock lock(mutex);
            order.push_back(i);
        });
        asking.get_future().wait();
        ASSERT_TRUE(test::wait_until([&] { return slots.waiting() == std::size_t(i) + 1; }));
    }
    EXPECT_TRUE(slots.wanted());
    busy.reset();
    EXPECT_TRUE(test::wait_until([&] {
        const std::scoped_lock lock(mutex);
        return order.size() == 4;
    }));
    requests.clear();
    EXPECT_EQ(order, (std::vector<int>{0, 1, 2, 3}));
    EXPECT_FALSE(slots.wanted());
    EXPECT_TRUE(slots.try_take()) << "every slot came back";
}

TEST(IndexSlots, AStoppedWaiterLeavesTheLine) {
    IndexSlots slots(1);
    auto busy = slots.try_take();
    std::stop_source first;
    auto stopped =
        std::async(std::launch::async, [&] { (void)slots.take(first.get_token(), soon()); });
    ASSERT_TRUE(test::wait_until([&] { return slots.waiting() == 1; }));
    auto second = std::async(std::launch::async, [&] { (void)slots.take({}, soon()); });
    ASSERT_TRUE(test::wait_until([&] { return slots.waiting() == 2; }));
    first.request_stop();
    EXPECT_THROW(stopped.get(), core::Cancelled);
    EXPECT_TRUE(slots.wanted());
    busy.reset();
    EXPECT_EQ(second.wait_for(deadline), std::future_status::ready);
}

TEST(IndexSlots, AWaiterWhoseTimeIsUpLeavesTheLineEmptyHanded) {
    IndexSlots slots(1);
    const auto busy = slots.try_take();
    EXPECT_FALSE(slots.take({}, std::chrono::steady_clock::now()));
    EXPECT_FALSE(slots.wanted());
}

TEST(IndexSlots, NeverMoreThanCountAtATime) {
    IndexSlots slots(2);
    std::atomic<int> inside{0};
    std::atomic<int> most{0};
    const auto work = [&] {
        const int now = inside.fetch_add(1) + 1;
        int seen = most.load();
        while (now > seen && !most.compare_exchange_weak(seen, now)) {
        }
        std::this_thread::yield();
        inside.fetch_sub(1);
    };
    {
        std::vector<std::jthread> hosts;
        for (int i = 0; i < 8; ++i) {
            hosts.emplace_back([&, i](const std::stop_token& stop) {
                for (int n = 0; n < 200; ++n) {
                    if (i % 2 == 0) {
                        const auto slot = slots.take(stop, soon());
                        work();
                    } else if (const auto slot = slots.try_take()) {
                        work();
                    }
                }
            });
        }
        for (auto& host : hosts) {
            host.join(); // joined, not stopped
        }
    }
    EXPECT_LE(most.load(), 2);
    EXPECT_FALSE(slots.wanted());
}

/// Calls `look` whenever the workspace asks for events: on the host thread.
class LookWatcher final : public watch::Watcher {
public:
    using Look = std::function<void(std::vector<watch::WatchEvent>&)>;

    explicit LookWatcher(Look look) : look_(std::move(look)) {}

    watch::AddResult add_directory(std::string_view /*dir*/) override {
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/, std::vector<watch::WatchEvent>& out) override {
        look_(out);
    }

    void flush() override {}

private:
    Look look_;
};

/// Stops one workspace's host thread after each chunk of its bulk index, where it
/// looks for events, until the test lets it go on.
class ChunkGate {
public:
    /// HostOptions::watcher: the gate for `root`, a null watcher for any other.
    auto only(const fs::path& root) {
        return [this, root](const fs::path& opened) -> std::unique_ptr<watch::Watcher> {
            // The same directory, not the same spelling: Windows may name it by an 8.3
            // short form where the host has the long one.
            std::error_code ec;
            if (!fs::equivalent(opened, root, ec)) {
                return std::make_unique<watch::NullWatcher>();
            }
            return std::make_unique<LookWatcher>([this](auto& /*events*/) { pass(); });
        };
    }

    void hold(const session::WorkspaceHost& host) {
        const std::scoped_lock lock(mutex_);
        host_ = &host;
    }

    bool holding() const {
        const std::scoped_lock lock(mutex_);
        return holding_;
    }

    void one_more() {
        const std::scoped_lock lock(mutex_);
        allowed_ = host_->status().files_done;
        moved_.notify_all();
    }

    void open() {
        const std::scoped_lock lock(mutex_);
        host_ = nullptr;
        moved_.notify_all();
    }

    ~ChunkGate() = default;
    ChunkGate() = default;
    ChunkGate(const ChunkGate&) = delete;
    ChunkGate& operator=(const ChunkGate&) = delete;
    ChunkGate(ChunkGate&&) = delete;
    ChunkGate& operator=(ChunkGate&&) = delete;

private:
    void pass() {
        std::unique_lock lock(mutex_);
        const auto may = [this] {
            return host_ == nullptr || host_->status().files_done <= allowed_;
        };
        holding_ = !may();
        // Bounded: a failed assertion must not leave the host's thread here.
        static_cast<void>(moved_.wait_for(lock, deadline, may));
        holding_ = false;
    }

    mutable std::mutex mutex_;
    std::condition_variable moved_;
    const session::WorkspaceHost* host_ = nullptr;
    std::size_t allowed_ = 0; // files indexed before it stops
    bool holding_ = false;
};

class SharedSlotsTest : public testing::Test {
protected:
    fs::path repo(const std::string& name) const { return scratch_.path() / name; }

    session::RegistryOptions options(std::size_t count) {
        session::RegistryOptions o;
        o.concurrent_indexes = count;
        o.host.registry = &analysis::parse::LanguageRegistry::builtin();
        o.host.clock = &clock_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.watcher = [](const fs::path&) { return std::make_unique<watch::NullWatcher>(); };
        o.host.threads = 2;
        o.host.tick = 5ms;
        o.host.first_chunk = 8;
        o.host.max_chunk = 8; // many chunks: many chances to take turns
        o.host.integrate_all_below = 8;
        return o;
    }

    static bool finds(const session::Answerable& answer, const std::string& name) {
        return answer.snapshot != nullptr &&
               !indexer::resolve_symbol(*answer.snapshot, name).empty();
    }

    static bool indexing(const session::WorkspaceHost& host) {
        return host.integrations().begun > 0 && host.status().files_pending > 0;
    }

    core::FakeClock clock_;
    test::TempDir scratch_;
};

TEST_F(SharedSlotsTest, WithEverySlotBusyAWorkspaceStillAnswersAndWaitsToIndexTheRest) {
    test::make_chain_repo(repo("big"), "alpha", 120);
    test::make_chain_repo(repo("small"), "beta", 5);
    session::WorkspaceRegistry registry(options(2));
    auto one = registry.options().host.slots->try_take();
    auto two = registry.options().host.slots->try_take();
    ASSERT_TRUE(one && two);
    const session::Lease big = registry.acquire(repo("big"));
    const session::Lease small = registry.acquire(repo("small"));

    const auto answer = big.host().prepare({{}, "alphaFn77"}, {}, deadline);
    EXPECT_TRUE(finds(answer, "alphaFn77"));
    EXPECT_GT(answer.snapshot->status().pending, 0U);
    EXPECT_FALSE(small.host().settle({}, deadline).timed_out) << "a small one needs no slot";
    // Every further request is a pass of the host's loop: background was tried.
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(finds(big.host().prepare({{}, "alphaFn77"}, {}, deadline), "alphaFn77"));
    }
    EXPECT_EQ(big.host().integrations().begun, 0U);
    EXPECT_TRUE(big.host().settle({}, 50ms).timed_out) << "nor does a whole index jump the cap";

    one.reset();
    EXPECT_TRUE(test::wait_until([&] { return big.host().status().complete; }));
    // Given back by the pass after the one that completed it.
    EXPECT_TRUE(
        test::wait_until([&] { return registry.options().host.slots->try_take().has_value(); }));
}

TEST_F(SharedSlotsTest, ASettleOutOfTimeOrStoppedAtTheStartPostsNothing) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    session::WorkspaceRegistry registry(options(1));
    const session::Lease a = registry.acquire(repo("a"));
    EXPECT_TRUE(a.host().settle({}, 0ms).timed_out);
    std::stop_source stopped;
    stopped.request_stop();
    EXPECT_THROW(static_cast<void>(a.host().settle(stopped.get_token(), deadline)),
                 core::Cancelled);
    EXPECT_FALSE(a.host().loaded()) << "it woke the workspace for nobody";
}

// A chunk is often ready before a waiting request first looks at its clock and its
// token: both are looked at between two chunks too, or the request runs past them.
TEST_F(SharedSlotsTest, ASettleStoppedOnTheWayPostsNoFurtherChunk) {
    test::make_chain_repo(repo("a"), "alpha", 100); // two looks a chunk
    std::stop_source stopped;
    std::atomic<int> looks{1000}; // past the one that stops it until a chunk is next
    auto o = options(1);
    o.host.tick = 1h; // only the settle makes it look
    o.host.integrate_all_below = 1;
    o.host.first_chunk = o.host.max_chunk = 1; // each ready at once, and looking for events
    o.host.watcher = [&](const fs::path&) {
        return std::make_unique<LookWatcher>([&](auto& /*events*/) {
            if (++looks == 10) { // the language is loaded: steps are quick from here
                stopped.request_stop();
            }
        });
    };
    session::WorkspaceRegistry registry(std::move(o));
    const auto slots = registry.options().host.slots;
    auto busy = slots->try_take();
    const session::Lease a = registry.acquire(repo("a"));
    auto looks_at_the_end = std::async(std::launch::async, [&] {
        EXPECT_THROW(static_cast<void>(a.host().settle(stopped.get_token(), deadline)),
                     core::Cancelled);
        return looks.load();
    });
    ASSERT_TRUE(test::wait_until([&] { return slots->waiting() == 1; }));
    looks = 0;
    busy.reset();
    EXPECT_LT(looks_at_the_end.get(), 100) << "it ran on after its client left";
    EXPECT_FALSE(a.host().settle({}, deadline).timed_out);
}

// The chunks of `a` are counted out: it stands still, its slot in hand, until `b`
// is in line, does one more, and stands still again until `b` is done.
TEST_F(SharedSlotsTest, ARequestForAWholeIndexTakesOverFromTheBackground) {
    test::make_chain_repo(repo("a"), "alpha", 60);
    test::make_chain_repo(repo("b"), "beta", 60);
    auto o = options(1);
    ChunkGate gate;
    o.host.watcher = gate.only(repo("a"));
    session::WorkspaceRegistry registry(std::move(o));
    const auto slots = registry.options().host.slots;
    const session::Lease a = registry.acquire(repo("a"));
    const session::Lease b = registry.acquire(repo("b"));
    gate.hold(a.host());
    a.host().load();
    ASSERT_TRUE(test::wait_until([&] { return gate.holding(); }));
    ASSERT_FALSE(slots->try_take()) << "a is not indexing";
    auto settled = std::async(std::launch::async, [&] { return b.host().settle({}, deadline); });
    ASSERT_TRUE(test::wait_until([&] { return slots->waiting() == 1; }));
    gate.one_more();
    const auto answer = settled.get();
    EXPECT_FALSE(answer.timed_out) << "b waited for all of a";
    EXPECT_TRUE(finds(answer, "betaFn59"));
    EXPECT_GT(a.host().status().files_pending, 0U);
    gate.open();
    EXPECT_TRUE(test::wait_until([&] { return a.host().status().complete; })) << "a goes on";
}

TEST_F(SharedSlotsTest, TwoRequestsForAWholeIndexTakeTurns) {
    test::make_chain_repo(repo("a"), "alpha", 60);
    test::make_chain_repo(repo("b"), "beta", 12); // one chunk, then it needs no slot
    auto o = options(1);
    ChunkGate gate;
    o.host.watcher = gate.only(repo("a"));
    session::WorkspaceRegistry registry(std::move(o));
    const auto slots = registry.options().host.slots;
    auto busy = slots->try_take();
    const session::Lease a = registry.acquire(repo("a"));
    const session::Lease b = registry.acquire(repo("b"));
    gate.hold(a.host());
    const auto settle = [&](const session::Lease& lease) {
        return std::async(std::launch::async,
                          [&lease] { return lease.host().settle({}, deadline); });
    };
    auto first = settle(a);
    ASSERT_TRUE(test::wait_until([&] { return slots->waiting() == 1; }));
    auto second = settle(b);
    ASSERT_TRUE(test::wait_until([&] { return slots->waiting() == 2; }));
    busy.reset(); // a does its first chunk and stands still
    EXPECT_FALSE(second.get().timed_out) << "b waited for all of a";
    EXPECT_GT(a.host().status().files_pending, 0U);
    gate.open();
    EXPECT_FALSE(first.get().timed_out);
}

// A settle that waits for a slot, or gave up waiting, holds up nobody.
TEST_F(SharedSlotsTest, AWorkspaceAnswersWhileItsWholeIndexWaitsInLine) {
    test::make_chain_repo(repo("a"), "alpha", 60);
    session::WorkspaceRegistry registry(options(1));
    const auto slots = registry.options().host.slots;
    auto busy = slots->try_take();
    const session::Lease a = registry.acquire(repo("a"));
    EXPECT_TRUE(a.host().settle({}, 20ms).timed_out);
    EXPECT_TRUE(finds(a.host().prepare({{}, "alphaFn40"}, {}, deadline), "alphaFn40"));
    EXPECT_TRUE(test::wait_until([&] { return !slots->wanted(); })) << "it left the line";

    auto asked = std::async(std::launch::async, [&] { return a.host().settle({}, deadline); });
    ASSERT_TRUE(test::wait_until([&] { return slots->waiting() == 1; }));
    EXPECT_TRUE(finds(a.host().prepare({{}, "alphaFn20"}, {}, deadline), "alphaFn20"));
    EXPECT_EQ(slots->waiting(), 1U);
    busy.reset();
    EXPECT_FALSE(asked.get().timed_out);
}

// Files that arrive while a settle runs, whenever that is, are bulk work like any
// other when they are many.
TEST_F(SharedSlotsTest, ABurstDuringASettleIsNotIndexedWithoutASlot) {
    for (int moment = 1; moment <= 8; ++moment) {
        const std::string name = "r" + std::to_string(moment);
        test::make_chain_repo(repo(name), "alpha", 5);
        std::atomic<int> looks{1000}; // past every moment until the workspace is loaded
        auto o = options(1);
        o.host.tick = 1h; // only a request makes it look
        o.host.watcher = [&](const fs::path& root) {
            return std::make_unique<LookWatcher>([&, root](auto& events) {
                if (++looks == moment) {
                    test::make_chain_repo(root / "late", "late", 40);
                    events.push_back({watch::WatchEvent::Kind::subtree, "late/"});
                }
            });
        };
        session::WorkspaceRegistry registry(std::move(o));
        auto busy = registry.options().host.slots->try_take();
        const session::Lease a = registry.acquire(repo(name));
        ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
        const std::size_t before = a.host().status().files_done;
        looks = 0;
        (void)a.host().settle({}, 50ms);
        ASSERT_TRUE(test::wait_until([&] { // a moment past its end comes with the next request
            (void)a.host().prepare({}, {}, deadline);
            return a.host().status().files_pending >= 40;
        }));
        EXPECT_EQ(a.host().status().files_done, before) << "at look " << moment;
        busy.reset();
        EXPECT_FALSE(a.host().settle({}, deadline).timed_out);
        EXPECT_GE(a.host().status().files_done, before + 40);
    }
}

TEST_F(SharedSlotsTest, AnEvictedWorkspaceGivesItsSlotBack) {
    test::make_chain_repo(repo("a"), "alpha", 240);
    test::make_chain_repo(repo("b"), "beta", 60);
    session::WorkspaceRegistry registry(options(1));
    const session::Lease a = registry.acquire(repo("a"));
    const session::Lease b = registry.acquire(repo("b"));
    a.host().load();
    ASSERT_TRUE(test::wait_until([&] { return indexing(a.host()); }));
    a.host().evict().get();
    EXPECT_FALSE(b.host().settle({}, deadline).timed_out);
    // And back again: what was indexed is kept, the rest waits its turn.
    EXPECT_FALSE(a.host().settle({}, deadline).timed_out);
}

TEST_F(SharedSlotsTest, ClosingDoesNotWaitForASlot) {
    test::make_chain_repo(repo("a"), "alpha", 60);
    auto registry = std::make_unique<session::WorkspaceRegistry>(options(1));
    const auto slots = registry->options().host.slots;
    auto busy = slots->try_take();
    {
        const session::Lease a = registry->acquire(repo("a"));
        auto asked = std::async(std::launch::async, [&] { return a.host().settle({}, deadline); });
        ASSERT_TRUE(test::wait_until([&] { return slots->wanted(); }));
        EXPECT_EQ(a.host().evict().wait_for(deadline), std::future_status::ready);
        auto closed = std::async(std::launch::async, [&] { registry.reset(); });
        // The lease still holds the host: what stops it is its own destruction.
        EXPECT_EQ(closed.wait_for(deadline), std::future_status::ready);
        busy.reset();
        EXPECT_FALSE(asked.get().timed_out) << "it loads the workspace again";
    }
}

TEST_F(SharedSlotsTest, AProcessExitsWhileARequestWaitsForASlot) {
    test::make_chain_repo(repo("a"), "alpha", 60);
    auto registry = std::make_unique<session::WorkspaceRegistry>(options(1));
    const auto slots = registry->options().host.slots;
    const auto busy = slots->try_take(); // and never given back
    {
        const session::Lease a = registry->acquire(repo("a"));
        std::stop_source client;
        auto asked = std::async(std::launch::async,
                                [&] { return a.host().settle(client.get_token(), deadline); });
        ASSERT_TRUE(test::wait_until([&] { return slots->wanted(); }));
        client.request_stop(); // as a session does with its requests when it ends
        EXPECT_THROW(asked.get(), core::Cancelled);
    }
    auto closed = std::async(std::launch::async, [&] { registry.reset(); });
    EXPECT_EQ(closed.wait_for(deadline), std::future_status::ready);
    EXPECT_FALSE(slots->wanted());
}

} // namespace
