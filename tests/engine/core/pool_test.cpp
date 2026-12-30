// Ordering is proven with gates (promises the test opens), never with sleeps:
// a worker is parked on a gate while the test queues work behind it.
#include "engine/core/interactive_pool.hpp"
#include "engine/core/thread_pool.hpp"
#include "pool_gate.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <future>
#include <latch>
#include <map>
#include <mutex>
#include <numeric>
#include <set>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#include <sys/resource.h>
#endif

namespace {

using ulsp::core::BackgroundPool;
using ulsp::core::Cancelled;
using ulsp::core::InteractivePool;
using ulsp::core::TaskHandle;
using ulsp::test::Gate;
using ulsp::test::wait_for_stop;

TEST(EnginePool, BackgroundTakesWindowsOf16LargestFirst) {
    BackgroundPool pool(1);
    Gate gate;
    pool.submit(0, gate.task());
    gate.started();
    std::vector<std::uint64_t> costs;
    for (std::uint64_t i = 0; i < 20; ++i) {
        costs.push_back((i * 7) % 20);
    }
    std::vector<std::uint64_t> ran;
    std::vector<TaskHandle> handles;
    for (const auto cost : costs) {
        handles.push_back(
            pool.submit(cost, [&ran, cost](const std::stop_token&) { ran.push_back(cost); }));
    }
    gate.open();
    for (const auto& h : handles) {
        h.wait();
    }
    std::vector<std::uint64_t> first(costs.begin(), costs.begin() + 16);
    std::vector<std::uint64_t> rest(costs.begin() + 16, costs.end());
    std::ranges::sort(first, std::greater{});
    std::ranges::sort(rest, std::greater{});
    first.insert(first.end(), rest.begin(), rest.end());
    EXPECT_EQ(ran, first); // FIFO across windows, LPT within one
}

TEST(EnginePool, EqualCostsKeepFifoOrderWithinAWindow) {
    BackgroundPool pool(1);
    Gate gate;
    pool.submit(0, gate.task());
    gate.started();
    std::vector<int> ran;
    std::vector<TaskHandle> handles;
    for (int i = 0; i < 10; ++i) {
        handles.push_back(pool.submit(5, [&ran, i](const std::stop_token&) { ran.push_back(i); }));
    }
    gate.open();
    for (const auto& h : handles) {
        h.wait();
    }
    EXPECT_TRUE(std::ranges::is_sorted(ran));
}

TEST(EnginePool, RunningTaskObservesCancellation) {
    BackgroundPool pool(2);
    std::promise<void> started;
    bool saw_stop = false;
    TaskHandle running = pool.submit(1, [&](const std::stop_token& stop) {
        started.set_value();
        wait_for_stop(stop);
        saw_stop = stop.stop_requested();
    });
    started.get_future().wait();
    EXPECT_FALSE(running.done());
    running.cancel();
    running.wait();
    EXPECT_TRUE(saw_stop);
}

TEST(EnginePool, TaskExceptionReachesTheWaiter) {
    BackgroundPool pool(1);
    TaskHandle h = pool.submit(
        1, [](const std::stop_token&) { throw ulsp::core::IoError("test", "boom", "none"); });
    EXPECT_THROW(h.wait(), ulsp::core::IoError);
}

TEST(EnginePool, ATaskWaitingOnWorkItSubmittedDuringShutdownDoesNotHang) {
    std::promise<void> started;
    bool cleanup_cancelled = false;
    {
        BackgroundPool pool(1);
        pool.submit(0, [&](const std::stop_token& stop) {
            started.set_value();
            wait_for_stop(stop);
            // The only worker is this one: a queued cleanup would never run.
            const TaskHandle cleanup = pool.submit(0, [](const std::stop_token&) {});
            try {
                cleanup.wait();
            } catch (const Cancelled&) {
                cleanup_cancelled = true;
            }
        });
        started.get_future().wait();
    }
    EXPECT_TRUE(cleanup_cancelled);
}

TEST(EnginePool, SubmittingDuringShutdownIsCancelledNotRun) {
    std::promise<void> started;
    TaskHandle late;
    bool late_ran = false;
    {
        BackgroundPool pool(1);
        pool.submit(0, [&](const std::stop_token& stop) {
            started.set_value();
            wait_for_stop(stop);
            late = pool.submit(0, [&late_ran](const std::stop_token&) { late_ran = true; });
        });
        started.get_future().wait();
    }
    EXPECT_FALSE(late_ran);
    EXPECT_THROW(late.wait(), Cancelled);
}

TEST(EnginePool, BackgroundPoolKnowsItsOwnWorkers) {
    BackgroundPool pool(1);
    EXPECT_FALSE(pool.runs_on_this_thread());
    bool inside = false;
    pool.submit(0, [&](const std::stop_token&) { inside = pool.runs_on_this_thread(); }).wait();
    EXPECT_TRUE(inside);
}

TEST(EnginePool, EmptyHandleWaitIsAnInvariantError) {
    const TaskHandle empty;
    EXPECT_FALSE(empty.valid());
    EXPECT_THROW(empty.wait(), ulsp::core::InvariantError);
}

TEST(EnginePool, ZeroThreadsIsAnInvariantError) {
    EXPECT_THROW(BackgroundPool{0}, ulsp::core::InvariantError);
}

#if defined(__linux__)

struct ThreadPriority {
    int nice = 0;
    long ioprio = 0;
};

ThreadPriority this_thread_priority() {
    const auto tid = static_cast<id_t>(::gettid());
    return {::getpriority(PRIO_PROCESS, tid), ::syscall(SYS_ioprio_get, 1 /* WHO_PROCESS */, tid)};
}

TEST(EnginePool, BackgroundThreadsRunTenNiceStepsLowerAtTheLowestBestEffortIoPriority) {
    const ThreadPriority caller = this_thread_priority();
    ulsp::core::BackgroundPool pool(1, ulsp::core::Priority::background);
    ThreadPriority seen;
    pool.submit(0, [&seen](const std::stop_token&) { seen = this_thread_priority(); }).wait();
    EXPECT_EQ(seen.nice, std::min(caller.nice + 10, 19)) << "relative to the caller, capped";
    // Best effort (class 2), level 7: lowest that still gets the disk under
    // contention. Not the idle class: demand indexing for a request runs here.
    EXPECT_EQ(seen.ioprio, (2L << 13) | 7);
}

// A worker starts the next one, which begins with the priority of who starts it.
TEST(EnginePool, ABackgroundThreadThatAnotherOneStartsIsNoLowerThanThat) {
    const int caller = this_thread_priority().nice;
    ulsp::core::BackgroundPool pool(3, ulsp::core::Priority::background);
    std::latch all(3); // one task on each worker
    std::array<int, 3> seen{};
    std::array<TaskHandle, 3> tasks;
    for (std::size_t i = 0; i < tasks.size(); ++i) {
        tasks.at(i) = pool.submit(0, [&, i](const std::stop_token&) {
            all.arrive_and_wait();
            seen.at(i) = this_thread_priority().nice;
        });
    }
    for (const auto& task : tasks) {
        task.wait();
    }
    const int lower = std::min(caller + 10, 19);
    EXPECT_EQ(seen, (std::array{lower, lower, lower}));
}

TEST(EnginePool, NormalPriorityThreadsKeepTheCallersPriority) {
    const ThreadPriority caller = this_thread_priority();
    InteractivePool interactive(1);
    ThreadPriority seen;
    interactive
        .submit("", std::nullopt,
                [&seen](const std::stop_token&) { seen = this_thread_priority(); })
        .wait();
    EXPECT_EQ(seen.nice, caller.nice);
    EXPECT_EQ(seen.ioprio, caller.ioprio);
}

#elif defined(__APPLE__)

TEST(EnginePool, BackgroundThreadsRunLowerAndTheKernelThrottlesNoneOfTheirReads) {
    struct {
        qos_class_t qos = QOS_CLASS_UNSPECIFIED;
        int relative = 0;
        int darwin_background = -1;
    } seen;

    ulsp::core::BackgroundPool pool(1, ulsp::core::Priority::background);
    pool.submit(0,
                [&seen](const std::stop_token&) {
                    ::pthread_get_qos_class_np(::pthread_self(), &seen.qos, &seen.relative);
                    seen.darwin_background = ::getpriority(PRIO_DARWIN_THREAD, 0);
                })
        .wait();
    // A class below the default one, or Darwin's background state, throttles disk reads: a
    // request whose files are indexed here then waits for every other program on the machine.
    EXPECT_EQ(seen.qos, QOS_CLASS_DEFAULT);
    EXPECT_EQ(seen.relative, QOS_MIN_RELATIVE_PRIORITY);
    EXPECT_EQ(seen.darwin_background, 0);
}

#endif

} // namespace
