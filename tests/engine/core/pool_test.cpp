// Ordering is proven with gates (promises the test opens), never with sleeps:
// a worker is parked on a gate while the test queues work behind it.
#include "engine/core/interactive_pool.hpp"
#include "engine/core/thread_pool.hpp"
#include "pool_gate.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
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

// The one that waits runs the other itself: both are running then, and both are stopped.
TEST(EnginePool, ShutdownStopsATaskThatItsWaiterRunsAndTheWaiter) {
    std::promise<void> started;
    bool inner_stopped = false;
    bool outer_stopped = false;
    {
        BackgroundPool pool(1);
        pool.submit(0, [&](const std::stop_token& outer) {
            pool.submit(0,
                        [&](const std::stop_token& inner) {
                            started.set_value();
                            wait_for_stop(inner);
                            inner_stopped = inner.stop_requested();
                        })
                .wait();
            wait_for_stop(outer);
            outer_stopped = outer.stop_requested();
        });
        EXPECT_EQ(started.get_future().wait_for(std::chrono::seconds{30}),
                  std::future_status::ready)
            << "nobody runs it";
    }
    EXPECT_TRUE(inner_stopped);
    EXPECT_TRUE(outer_stopped);
}

// Each runs inside the one that waits for it, and the innermost ends only when those are stopped: a
// shutdown that stops them after it has returned never ends.
TEST(EnginePool, ShutdownStopsEveryTaskOfAWorkerWhileTheInnermostStillRuns) {
    const auto stopped_in_time = [](const std::stop_token& stop) {
        std::mutex mutex;
        std::condition_variable_any never;
        std::unique_lock lock(mutex);
        never.wait_for(lock, stop, std::chrono::seconds{10}, [] { return false; });
        return stop.stop_requested();
    };
    std::promise<void> started;
    bool outer_stopped = false;
    bool middle_stopped = false;
    {
        BackgroundPool pool(1);
        pool.submit(0, [&](const std::stop_token& outer) {
            pool.submit(0,
                        [&](const std::stop_token& middle) {
                            pool.submit(0,
                                        [&](const std::stop_token&) {
                                            started.set_value();
                                            outer_stopped = stopped_in_time(outer);
                                            middle_stopped = stopped_in_time(middle);
                                        })
                                .wait();
                        })
                .wait();
        });
        EXPECT_EQ(started.get_future().wait_for(std::chrono::seconds{30}),
                  std::future_status::ready)
            << "nobody runs it";
    }
    EXPECT_TRUE(outer_stopped);
    EXPECT_TRUE(middle_stopped);
}

TEST(EnginePool, ATaskThatWaitsForAnotherLeavesTheRestOfTheQueueInOrder) {
    std::vector<int> ran;
    std::promise<void> ended;
    BackgroundPool pool(1);
    pool.submit(0, [&](const std::stop_token&) {
        pool.submit(0, [&](const std::stop_token&) { ran.push_back(1); });
        const TaskHandle failing = pool.submit(0, [&](const std::stop_token&) {
            ran.push_back(2);
            throw ulsp::core::IoError("test", "boom", "none");
        });
        pool.submit(0, [&](const std::stop_token&) {
            ran.push_back(3);
            ended.set_value();
        });
        EXPECT_THROW(failing.wait(), ulsp::core::IoError);
        ran.push_back(0);
    });
    ASSERT_EQ(ended.get_future().wait_for(std::chrono::seconds{30}), std::future_status::ready);
    EXPECT_EQ(ran, (std::vector<int>{2, 0, 1, 3}));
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

// Who pushes starts the thread, which begins with that one's priority: here a lowered worker.
TEST(EnginePool, ABackgroundThreadThatAnotherOneStartsIsNoLowerThanThat) {
    const int caller = this_thread_priority().nice;
    int first = 0;
    int second = 0;
    bool started = false;
    std::promise<void> ran;
    ulsp::core::BackgroundPool pool(2, ulsp::core::Priority::background); // joined before those go
    pool.submit(0,
                [&](const std::stop_token&) {
                    first = this_thread_priority().nice;
                    pool.submit(0, [&](const std::stop_token&) {
                        second = this_thread_priority().nice;
                        ran.set_value();
                    });
                    // Held here, so another thread runs it, unless the system gives none.
                    started = ran.get_future().wait_for(std::chrono::seconds{30}) ==
                              std::future_status::ready;
                })
        .wait();
    ASSERT_TRUE(started) << "no second thread came";
    EXPECT_EQ(first, std::min(caller + 10, 19));
    EXPECT_EQ(second, first);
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
