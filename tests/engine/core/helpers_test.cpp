#include "engine/core/error.hpp"
#include "engine/core/helpers.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <latch>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace ulsp::test {
namespace {

TEST(Helpers, EachThingIsDoneOnce) {
    for (const std::size_t threads : {0U, 1U, 2U, 5U}) {
        core::Helpers helpers(threads);
        for (const std::size_t n : {0U, 1U, 3U, 200U}) {
            std::vector<std::atomic<int>> done(n);
            helpers.each(n, [&](std::size_t i) { ++done[i]; });
            for (std::size_t i = 0; i < n; ++i) {
                EXPECT_EQ(done[i], 1) << i << " of " << n << " on " << threads;
            }
        }
    }
}

// Each waits for all the others: one thread alone would never get past the first.
TEST(Helpers, AsManyWorkAtOnceAsWereAskedFor) {
    constexpr std::size_t threads = 4;
    core::Helpers helpers(threads);
    std::latch all(threads);
    std::mutex mutex;
    std::set<std::thread::id> on;
    helpers.each(threads, [&](std::size_t) {
        all.arrive_and_wait();
        const std::scoped_lock lock(mutex);
        on.insert(std::this_thread::get_id());
    });
    EXPECT_EQ(on.size(), threads);
    EXPECT_TRUE(on.contains(std::this_thread::get_id()));
}

// Two files to read are no work for the threads of sixteen cores.
TEST(Helpers, NoMoreAreStartedThanHaveSomethingToDo) {
    core::Helpers helpers(16);
    EXPECT_EQ(helpers.started(), 0U);
    std::atomic<std::size_t> done{0};
    const auto count = [&](std::size_t) { ++done; };
    helpers.each(1, count);
    EXPECT_EQ(helpers.started(), 0U);
    helpers.each(2, count);
    EXPECT_EQ(helpers.started(), 1U);
    helpers.each(5, count);
    EXPECT_EQ(helpers.started(), 4U);
    helpers.each(2, count);
    EXPECT_EQ(helpers.started(), 4U) << "those that are there stay";
    helpers.each(100, count);
    EXPECT_EQ(helpers.started(), 15U);
    EXPECT_EQ(done, 110U);
}

TEST(Helpers, AloneItIsTheCallersThreadInOrder) {
    core::Helpers helpers(1);
    std::vector<std::size_t> order;
    helpers.each(5, [&](std::size_t i) { order.push_back(i); });
    EXPECT_EQ(order, (std::vector<std::size_t>{0, 1, 2, 3, 4}));
}

// What throws ends the list, on whichever thread it was, and the next list is a new one.
TEST(Helpers, AnErrorEndsTheListAndReachesTheCaller) {
    core::Helpers helpers(4);
    std::atomic<std::size_t> begun{0};
    std::latch together(4);
    EXPECT_THROW(helpers.each(100'000,
                              [&](std::size_t i) {
                                  if (i < 4) {
                                      together.arrive_and_wait();
                                      throw core::Cancelled("test", "stopped", "none");
                                  }
                                  ++begun;
                              }),
                 core::Cancelled);
    EXPECT_EQ(begun, 0U);
    helpers.each(10, [&](std::size_t) { ++begun; });
    EXPECT_EQ(begun, 10U);
}

} // namespace
} // namespace ulsp::test
