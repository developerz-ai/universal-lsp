// Ordering is proven with gates (promises the test opens), never with sleeps:
// a worker is parked on a gate while the test queues work behind it.
#include "engine/core/thread_pool.hpp"

#include <gtest/gtest.h>

#include <algorithm>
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
using ulsp::core::FileId;
using ulsp::core::InteractivePool;
using ulsp::core::TaskHandle;

/// Parks one worker until `open()`; `started()` blocks until it is parked.
class Gate {
public:
    auto task() {
        return [this](const std::stop_token&) {
            started_.set_value();
            open_future_.wait();
        };
    }

    void started() { started_future_.wait(); }

    void open() { open_.set_value(); }

private:
    std::promise<void> started_;
    std::shared_future<void> started_future_ = started_.get_future().share();
    std::promise<void> open_;
    std::shared_future<void> open_future_ = open_.get_future().share();
};

/// Blocks until its stop token fires — a task that only ends by cancellation.
void wait_for_stop(const std::stop_token& stop) {
    std::mutex mutex;
    std::condition_variable_any never;
    std::unique_lock lock(mutex);
    never.wait(lock, stop, [] { return false; });
}

TEST(EnginePool, InteractiveLaneRunsInSubmissionOrder) {
    InteractivePool pool(1);
    Gate gate;
    const FileId doc{7};
    pool.submit(doc, gate.task());
    gate.started();
    std::vector<int> order;
    std::vector<TaskHandle> handles;
    for (int i = 0; i < 50; ++i) {
        handles.push_back(
            pool.submit(doc, [&order, i](const std::stop_token&) { order.push_back(i); }));
    }
    gate.open();
    for (const auto& h : handles) {
        h.wait();
    }
    std::vector<int> expected(50);
    std::iota(expected.begin(), expected.end(), 0);
    EXPECT_EQ(order, expected);
}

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

TEST(EnginePool, DocumentAlwaysRunsOnTheSameWorker) {
    InteractivePool pool(4);
    std::mutex mutex;
    std::map<std::uint32_t, std::set<std::thread::id>> seen;
    std::vector<TaskHandle> handles;
    for (int round = 0; round < 5; ++round) {
        for (std::uint32_t doc = 0; doc < 32; ++doc) {
            handles.push_back(pool.submit(FileId{doc}, [&, doc](const std::stop_token&) {
                const std::scoped_lock lock(mutex);
                seen[doc].insert(std::this_thread::get_id());
            }));
        }
    }
    for (const auto& h : handles) {
        h.wait();
    }
    std::set<std::thread::id> all;
    for (const auto& [doc, threads] : seen) {
        EXPECT_EQ(threads.size(), 1U) << "doc " << doc;
        all.insert(threads.begin(), threads.end());
        EXPECT_EQ(pool.worker_for(FileId{doc}), pool.worker_for(FileId{doc}));
    }
    EXPECT_GT(all.size(), 1U) << "32 sequential ids all routed to one worker";
}

TEST(EnginePool, CancelledBeforeStartNeverRunsAndWaitThrowsCancelled) {
    InteractivePool pool(1);
    Gate gate;
    pool.submit(FileId{1}, gate.task());
    gate.started();
    bool ran = false;
    TaskHandle victim = pool.submit(FileId{1}, [&ran](const std::stop_token&) { ran = true; });
    victim.cancel();
    gate.open();
    EXPECT_THROW(victim.wait(), Cancelled);
    EXPECT_FALSE(ran);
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

TEST(EnginePool, ShutdownStopsRunningJoinsAndCancelsQueued) {
    std::promise<void> started;
    bool finished = false;
    TaskHandle queued;
    {
        InteractivePool pool(1);
        pool.submit(FileId{3}, [&](const std::stop_token& stop) {
            started.set_value();
            wait_for_stop(stop);
            finished = true;
        });
        started.get_future().wait();
        queued = pool.submit(FileId{3}, [](const std::stop_token&) {});
    }
    EXPECT_TRUE(finished); // the destructor joined the worker
    EXPECT_TRUE(queued.done());
    EXPECT_THROW(queued.wait(), Cancelled);
}

TEST(EnginePool, ShutdownCompletesQueuedHandlesBeforeRunningStopCallbacks) {
    std::promise<void> started;
    TaskHandle queued;
    bool queued_cancelled = false;
    std::latch callback_ran(1);
    {
        InteractivePool pool(1);
        pool.submit(FileId{3}, [&](const std::stop_token& stop) {
            // Runs on the destroying thread, inside the stop request.
            const std::stop_callback on_stop(stop, [&] {
                try {
                    queued.wait();
                } catch (const Cancelled&) {
                    queued_cancelled = true;
                }
                callback_ran.count_down();
            });
            started.set_value();
            callback_ran.wait(); // parked until on_stop ran: it cannot be unregistered first
        });
        started.get_future().wait();
        queued = pool.submit(FileId{3}, [](const std::stop_token&) {});
    }
    EXPECT_TRUE(queued_cancelled);
}

TEST(EnginePool, ShutdownCompletesEveryLanesQueueBeforeAnyStopCallback) {
    std::latch started(2);
    std::latch callback_ran(1);
    TaskHandle queued;
    bool queued_cancelled = false;
    {
        InteractivePool pool(2);
        // The destructor visits lanes in index order: the waiting callback is on lane 0.
        FileId first{0};
        while (pool.worker_for(first) != 0) {
            first = FileId{first.value() + 1};
        }
        FileId second{0};
        while (pool.worker_for(second) != 1) {
            second = FileId{second.value() + 1};
        }
        pool.submit(first, [&](const std::stop_token& stop) {
            const std::stop_callback on_stop(stop, [&] {
                try {
                    queued.wait(); // queued behind a lane-1 task that only ends on stop
                } catch (const Cancelled&) {
                    queued_cancelled = true;
                }
                callback_ran.count_down();
            });
            started.count_down();
            callback_ran.wait();
        });
        pool.submit(second, [&](const std::stop_token& stop) {
            started.count_down();
            wait_for_stop(stop);
        });
        started.wait();
        queued = pool.submit(second, [](const std::stop_token&) {});
    }
    EXPECT_TRUE(queued_cancelled);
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

TEST(EnginePool, ShutdownStopsEveryLaneBeforeJoiningAny) {
    std::latch both_stopped(2);
    std::latch both_started(3);
    {
        InteractivePool pool(2);
        FileId other{1};
        while (pool.worker_for(other) == pool.worker_for(FileId{0})) {
            other = FileId{other.value() + 1};
        }
        for (const FileId doc : {FileId{0}, other}) {
            pool.submit(doc, [&](const std::stop_token& stop) {
                both_started.count_down();
                wait_for_stop(stop);
                both_stopped.arrive_and_wait(); // needs the other lane stopped too
            });
        }
        both_started.arrive_and_wait();
    }
    SUCCEED(); // reaching here is the assertion: destruction did not deadlock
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
    EXPECT_THROW(InteractivePool{0}, ulsp::core::InvariantError);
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

TEST(EnginePool, NormalPriorityThreadsKeepTheCallersPriority) {
    const ThreadPriority caller = this_thread_priority();
    InteractivePool interactive(1);
    ThreadPriority seen;
    interactive
        .submit(FileId{1}, [&seen](const std::stop_token&) { seen = this_thread_priority(); })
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
