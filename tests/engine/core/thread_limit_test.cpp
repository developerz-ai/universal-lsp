// How many threads a pool holds, and what it does where the system gives no more: a container's
// pids.max, TasksMax of a service. A daemon had 17 for each workspace on 8 cores, at rest, and once
// the limit was met no other workspace could be opened.
#include "../daemon/no_new_threads.hpp"
#include "engine/core/error.hpp"
#include "engine/core/thread_pool.hpp"
#include "gate.hpp"

#include <gtest/gtest.h>

#include <algorithm>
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

TEST(EnginePoolThreads, AreThoseItsTasksNeededAtOnceAndOneToSpare) {
    const auto before = threads();
    BackgroundPool pool(8);
    EXPECT_EQ(threads(), before + 1);
    Gate gate;
    std::vector<TaskHandle> tasks;
    for (std::ptrdiff_t running = 1; running <= 8; ++running) {
        tasks.push_back(pool.submit(0, [&](const std::stop_token&) { gate.enter(); }));
        ASSERT_TRUE(gate.holds(static_cast<std::size_t>(running), 60s)) << "it has a thread";
        EXPECT_EQ(threads(), before + std::min<std::ptrdiff_t>(running + 1, 8));
    }
    gate.open();
    for (const auto& task : tasks) {
        task.wait();
    }
    EXPECT_EQ(threads(), before + 8) << "they stay: the next tasks have them at once";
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
