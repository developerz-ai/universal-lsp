// How many threads a pool holds, and what it does where the system gives no more: a container's
// pids.max, TasksMax of a service. A daemon had 17 for each workspace on 8 cores, at rest, and once
// the limit was met no other workspace could be opened.
#include "../daemon/no_new_threads.hpp"
#include "../daemon/repo_fixture.hpp"
#include "engine/core/error.hpp"
#include "engine/core/thread_pool.hpp"
#include "gate.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <string>
#include <vector>

namespace {

using namespace std::chrono_literals;
using ulsp::core::BackgroundPool;
using ulsp::core::TaskHandle;
using ulsp::test::Gate;
using ulsp::test::NoNewThreads;

std::ptrdiff_t threads() {
    namespace fs = std::filesystem;
    return std::distance(fs::directory_iterator("/proc/self/task"), fs::directory_iterator());
}

/// Eight tasks at once, each held until the last one runs: the threads after each has begun.
std::vector<std::ptrdiff_t> threads_as_eight_begin(BackgroundPool& pool) {
    Gate gate;
    std::vector<TaskHandle> tasks;
    std::vector<std::ptrdiff_t> seen;
    for (std::ptrdiff_t running = 1; running <= 8; ++running) {
        tasks.push_back(pool.submit(0, [&](const std::stop_token&) { gate.enter(); }));
        EXPECT_TRUE(gate.holds(static_cast<std::size_t>(running), 60s)) << "it has a thread";
        seen.push_back(threads());
    }
    gate.open();
    for (const auto& task : tasks) {
        task.wait();
    }
    return seen;
}

TEST(EnginePoolThreads, AreThoseItsTasksNeededAtOnceAndOneToSpare) {
    const BackgroundPool first(1); // ThreadSanitizer's own thread begins with the first other one
    const auto before = threads();
    BackgroundPool pool(8);
    EXPECT_EQ(threads(), before + 1);
    const std::vector<std::ptrdiff_t> grown = {before + 2, before + 3, before + 4, before + 5,
                                               before + 6, before + 7, before + 8, before + 8};
    EXPECT_EQ(threads_as_eight_begin(pool), grown);
    EXPECT_EQ(threads(), before + 8) << "they stay: the next tasks have them at once";

    // Asked for what it does not need, it keeps one; and grows again.
    pool.release_free_heaps();
    EXPECT_TRUE(ulsp::test::wait_until([&] { return threads() == before + 1; })) << threads();
    EXPECT_EQ(threads_as_eight_begin(pool), grown);
}

TEST(EnginePoolThreads, APoolGoesOnWithThoseItHas) {
    BackgroundPool pool(8);
    const NoNewThreads limit;
    if (!NoNewThreads::binds()) {
        GTEST_SKIP() << "root may start any number";
    }
    const auto before = threads();
    std::vector<int> ran(100, 0); // not bool: each its own byte
    std::vector<TaskHandle> tasks;
    tasks.reserve(ran.size());
    for (int& one : ran) {
        tasks.push_back(pool.submit(0, [&one](const std::stop_token&) { one = 1; }));
    }
    for (const auto& task : tasks) {
        task.wait();
    }
    EXPECT_EQ(ran, std::vector<int>(100, 1));
    EXPECT_EQ(threads(), before);
}

TEST(EnginePoolThreads, NoneAtAllIsAnErrorThatSaysWhatToDo) {
    const NoNewThreads limit;
    if (!NoNewThreads::binds()) {
        GTEST_SKIP() << "root may start any number";
    }
    try {
        const BackgroundPool pool(8);
        FAIL() << "it has no thread";
    } catch (const ulsp::core::IoError& e) {
        EXPECT_NE(e.problem().find("cannot start a thread"), std::string::npos) << e.problem();
        EXPECT_NE(e.fix().find("TasksMax"), std::string::npos) << e.fix();
    }
}

} // namespace
