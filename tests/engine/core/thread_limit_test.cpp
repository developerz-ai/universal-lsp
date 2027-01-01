// How many threads a pool holds, and what it does where the system gives no more: a container's
// pids.max, TasksMax of a service. A daemon had 17 for each workspace on 8 cores from the start,
// and once the limit was met no other workspace could be opened.
#include "../daemon/no_new_threads.hpp"
#include "../daemon/repo_fixture.hpp"
#include "engine/core/error.hpp"
#include "engine/core/thread_pool.hpp"
#include "gate.hpp"

#include <gtest/gtest.h>
#include <sys/types.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <future>
#include <iterator>
#include <latch>
#include <mutex>
#include <numeric>
#include <set>
#include <stdexcept>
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

TEST(EnginePoolThreads, AreThoseItsTasksNeedAtOnce) {
    const BackgroundPool first(1); // ThreadSanitizer's own thread begins with the first other one
    const auto before = threads();
    BackgroundPool pool(8);
    EXPECT_EQ(threads(), before + 1);
    std::vector<std::ptrdiff_t> grown(8);
    std::iota(grown.begin(), grown.end(), before + 1);
    EXPECT_EQ(threads_as_eight_begin(pool), grown);
    EXPECT_EQ(threads(), before + 8);
}

/// The threads that ran a task.
class Workers {
public:
    void ran() {
        const std::scoped_lock lock(mutex_);
        seen_.insert(::gettid());
    }

    std::size_t count() {
        const std::scoped_lock lock(mutex_);
        return seen_.size();
    }

private:
    std::mutex mutex_;
    std::set<pid_t> seen_;
};

// A thread keeps what its first task built: 1 MiB of arena, a parser, a Lua state.
TEST(EnginePoolThreads, ABurstFindsTheThreadsOfTheOneBefore) {
    BackgroundPool pool(8);
    Workers workers;
    for (int burst = 0; burst < 20; ++burst) {
        std::latch all(8); // one task on each worker
        std::vector<TaskHandle> tasks;
        for (int i = 0; i < 8; ++i) {
            tasks.push_back(pool.submit(0, [&](const std::stop_token&) {
                workers.ran();
                all.arrive_and_wait();
            }));
        }
        for (const auto& task : tasks) {
            task.wait();
        }
    }
    EXPECT_EQ(workers.count(), 8U);
}

// A save is three to five tasks, each waited for before the next.
TEST(EnginePoolThreads, OneTaskAfterTheOtherStartsNone) {
    BackgroundPool pool(8);
    Workers workers;
    for (int i = 0; i < 500; ++i) {
        pool.submit(0, [&](const std::stop_token&) { workers.ran(); }).wait();
        const auto throws = pool.submit(0, [&](const std::stop_token&) {
            workers.ran();
            throw std::runtime_error("a task that fails");
        });
        EXPECT_THROW(throws.wait(), std::runtime_error);
    }
    // A worker is free before anybody sees that its task is done: who comes back at once finds it.
    EXPECT_EQ(workers.count(), 1U);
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

// The pool may have two threads and gets no second one: who waits is the only worker there is.
TEST(EnginePoolThreads, AWorkerRunsWhatItWaitsForWhereNoOtherOneComes) {
    pid_t outer = 0;
    pid_t inner = 0;
    std::promise<void> ended;
    BackgroundPool pool(2); // joined before those go
    const NoNewThreads limit;
    if (!NoNewThreads::binds()) {
        GTEST_SKIP() << "root may start any number";
    }
    pool.submit(0, [&](const std::stop_token&) {
        outer = ::gettid();
        pool.submit(0, [&](const std::stop_token&) { inner = ::gettid(); }).wait();
        ended.set_value();
    });
    ASSERT_EQ(ended.get_future().wait_for(30s), std::future_status::ready) << "nobody runs it";
    EXPECT_EQ(inner, outer);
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
