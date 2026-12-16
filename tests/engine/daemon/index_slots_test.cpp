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
            const auto slot = slots.take(stop);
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
    auto stopped = std::async(std::launch::async, [&] { (void)slots.take(first.get_token()); });
    ASSERT_TRUE(test::wait_until([&] { return slots.waiting() == 1; }));
    auto second = std::async(std::launch::async, [&] { (void)slots.take({}); });
    ASSERT_TRUE(test::wait_until([&] { return slots.waiting() == 2; }));
    first.request_stop();
    EXPECT_THROW(stopped.get(), core::Cancelled);
    EXPECT_TRUE(slots.wanted());
    busy.reset();
    EXPECT_EQ(second.wait_for(deadline), std::future_status::ready);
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
                        const auto slot = slots.take(stop);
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
    EXPECT_GT(answer.snapshot->status().pending.size(), 0U);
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

TEST_F(SharedSlotsTest, ARequestForAWholeIndexTakesOverFromTheBackground) {
    test::make_chain_repo(repo("a"), "alpha", 240);
    test::make_chain_repo(repo("b"), "beta", 60);
    session::WorkspaceRegistry registry(options(1));
    const session::Lease a = registry.acquire(repo("a"));
    const session::Lease b = registry.acquire(repo("b"));
    a.host().load();
    ASSERT_TRUE(test::wait_until([&] { return indexing(a.host()); }));
    const auto settled = b.host().settle({}, deadline);
    EXPECT_GT(a.host().status().files_pending, 0U) << "b waited for all of a";
    ASSERT_FALSE(settled.timed_out);
    EXPECT_TRUE(finds(settled, "betaFn59"));
    EXPECT_TRUE(test::wait_until([&] { return a.host().status().complete; })) << "a goes on";
}

TEST_F(SharedSlotsTest, TwoRequestsForAWholeIndexTakeTurns) {
    test::make_chain_repo(repo("a"), "alpha", 240);
    test::make_chain_repo(repo("b"), "beta", 40);
    session::WorkspaceRegistry registry(options(1));
    const session::Lease a = registry.acquire(repo("a"));
    const session::Lease b = registry.acquire(repo("b"));
    auto long_one = std::async(std::launch::async, [&] { return a.host().settle({}, deadline); });
    ASSERT_TRUE(test::wait_until([&] { return a.host().status().files_done > 0; }));
    ASSERT_FALSE(b.host().settle({}, deadline).timed_out);
    EXPECT_EQ(long_one.wait_for(0s), std::future_status::timeout) << "b waited for all of a";
    EXPECT_FALSE(long_one.get().timed_out);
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
        auto evicted = a.host().evict(); // behind the request that waits
        std::stop_source cancel;
        auto cancelled = std::async(
            std::launch::async, [&] { return a.host().prepare({}, cancel.get_token(), deadline); });
        cancel.request_stop();
        EXPECT_THROW(cancelled.get(), core::Cancelled) << "its client does not wait either";
        auto closed = std::async(std::launch::async, [&] { registry.reset(); });
        // The lease still holds the host: what stops it is its own destruction.
        EXPECT_EQ(closed.wait_for(deadline), std::future_status::ready);
        busy.reset();
        EXPECT_FALSE(asked.get().timed_out);
        EXPECT_EQ(evicted.wait_for(deadline), std::future_status::ready);
    }
}

TEST_F(SharedSlotsTest, AProcessExitsWhileARequestWaitsForASlot) {
    test::make_chain_repo(repo("a"), "alpha", 60);
    auto registry = std::make_unique<session::WorkspaceRegistry>(options(1));
    const auto slots = registry->options().host.slots;
    const auto busy = slots->try_take(); // and never given back
    {
        const session::Lease a = registry->acquire(repo("a"));
        EXPECT_TRUE(a.host().settle({}, 20ms).timed_out);
        ASSERT_TRUE(test::wait_until([&] { return slots->wanted(); }));
    }
    auto closed = std::async(std::launch::async, [&] { registry.reset(); });
    EXPECT_EQ(closed.wait_for(deadline), std::future_status::ready);
    EXPECT_FALSE(slots->wanted());
}

} // namespace
