// The interactive pool with its threads (ADR 0023): the order fair_queue_test
// counts holds on real workers, and shutdown never hangs on what it cancels.
#include "engine/core/interactive_pool.hpp"
#include "pool_gate.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <latch>
#include <map>
#include <mutex>
#include <numeric>
#include <optional>
#include <string>
#include <vector>

namespace {

using ulsp::core::Cancelled;
using ulsp::core::InteractivePool;
using ulsp::core::TaskHandle;
using ulsp::test::Gate;
using ulsp::test::wait_for_stop;

TEST(EngineInteractivePool, OneSerialRunsInSubmissionOrderOnAnyWorker) {
    InteractivePool pool(4);
    Gate gate;
    pool.submit("ws", 7U, gate.task());
    gate.started();
    std::vector<int> order; // one serial: never two writers at once
    std::vector<TaskHandle> handles;
    for (int i = 0; i < 50; ++i) {
        handles.push_back(
            pool.submit("ws", 7U, [&order, i](const std::stop_token&) { order.push_back(i); }));
    }
    gate.open();
    for (const auto& h : handles) {
        h.wait();
    }
    std::vector<int> expected(50);
    std::iota(expected.begin(), expected.end(), 0);
    EXPECT_EQ(order, expected);
}

TEST(EngineInteractivePool, ADocumentNeverRunsTwiceAtOnce) {
    InteractivePool pool(8);
    std::mutex mutex;
    std::map<std::uint32_t, int> active;
    std::map<std::uint32_t, std::vector<int>> rounds;
    bool overlapped = false;
    std::vector<TaskHandle> handles;
    for (int round = 0; round < 5; ++round) {
        for (std::uint32_t doc = 0; doc < 32; ++doc) {
            handles.push_back(pool.submit("ws", doc, [&, doc, round](const std::stop_token&) {
                {
                    const std::scoped_lock lock(mutex);
                    overlapped = overlapped || ++active[doc] > 1;
                    rounds[doc].push_back(round);
                }
                const std::scoped_lock lock(mutex);
                --active[doc];
            }));
        }
    }
    for (const auto& h : handles) {
        h.wait();
    }
    EXPECT_FALSE(overlapped);
    for (const auto& [doc, seen] : rounds) {
        EXPECT_EQ(seen, (std::vector<int>{0, 1, 2, 3, 4})) << "doc " << doc;
    }
}

// The soak's head-of-line blocking, at the pool: one workspace's tasks that
// wait take half the workers, and another workspace's task runs beside them.
TEST(EngineInteractivePool, AWorkspaceHoldsAtMostHalfTheWorkersAndAnotherRunsBeside) {
    InteractivePool pool(4);
    ASSERT_EQ(pool.cap(), 2U);
    std::promise<void> release;
    const std::shared_future<void> released = release.get_future().share();
    std::atomic<int> started{0};
    std::vector<TaskHandle> stuck;
    for (int i = 0; i < 12; ++i) {
        stuck.push_back(pool.submit("stuck", std::nullopt, [&](const std::stop_token&) {
            started.fetch_add(1);
            released.wait();
        }));
    }
    // Runs only if a worker is free while every stuck task still waits.
    pool.submit("warm", std::nullopt, [](const std::stop_token&) {}).wait();
    EXPECT_LE(started.load(), 2) << "one workspace ran on more than half the workers";
    release.set_value();
    for (const auto& h : stuck) {
        h.wait();
    }
    EXPECT_EQ(started.load(), 12);
}

// Half of one worker rounds down to none: a cap of 0 would leave every request
// of a single-core host queued forever. The cap is at least one.
TEST(EngineInteractivePool, OneWorkerRunsEveryWorkspaceInTurn) {
    InteractivePool pool(1);
    EXPECT_EQ(pool.cap(), 1U);
    std::vector<std::string> ran; // one worker: one writer at a time
    std::vector<TaskHandle> handles;
    for (const char* key : {"a", "a", "b"}) {
        handles.push_back(pool.submit(
            key, std::nullopt, [&ran, key](const std::stop_token&) { ran.emplace_back(key); }));
    }
    for (const auto& h : handles) {
        h.wait();
    }
    EXPECT_EQ(ran.size(), 3U);
}

TEST(EngineInteractivePool, TwoWorkersGiveEachWorkspaceOneAndAnotherRunsBeside) {
    InteractivePool pool(2);
    ASSERT_EQ(pool.cap(), 1U);
    std::promise<void> release;
    const std::shared_future<void> released = release.get_future().share();
    std::atomic<int> started{0};
    std::vector<TaskHandle> stuck;
    for (int i = 0; i < 3; ++i) {
        stuck.push_back(pool.submit("stuck", std::nullopt, [&](const std::stop_token&) {
            started.fetch_add(1);
            released.wait();
        }));
    }
    pool.submit("warm", std::nullopt, [](const std::stop_token&) {}).wait();
    EXPECT_LE(started.load(), 1);
    release.set_value();
    for (const auto& h : stuck) {
        h.wait();
    }
    EXPECT_EQ(started.load(), 3);
}

TEST(EngineInteractivePool, CancelledBeforeStartNeverRunsAndWaitThrowsCancelled) {
    InteractivePool pool(1);
    Gate gate;
    pool.submit("ws", std::nullopt, gate.task());
    gate.started();
    bool ran = false;
    TaskHandle victim =
        pool.submit("ws", std::nullopt, [&ran](const std::stop_token&) { ran = true; });
    victim.cancel();
    gate.open();
    EXPECT_THROW(victim.wait(), Cancelled);
    EXPECT_FALSE(ran);
}

TEST(EngineInteractivePool, ShutdownStopsRunningJoinsAndCancelsQueued) {
    std::promise<void> started;
    bool finished = false;
    TaskHandle queued;
    {
        InteractivePool pool(1);
        pool.submit("ws", 3U, [&](const std::stop_token& stop) {
            started.set_value();
            wait_for_stop(stop);
            finished = true;
        });
        started.get_future().wait();
        queued = pool.submit("ws", 3U, [](const std::stop_token&) {});
    }
    EXPECT_TRUE(finished); // the destructor joined the worker
    EXPECT_TRUE(queued.done());
    EXPECT_THROW(queued.wait(), Cancelled);
}

TEST(EngineInteractivePool, ShutdownCompletesEveryQueuedHandleBeforeAnyStopCallback) {
    std::latch started(2);
    std::latch callback_ran(1);
    TaskHandle queued;
    bool queued_cancelled = false;
    {
        InteractivePool pool(2);
        pool.submit("a", std::nullopt, [&](const std::stop_token& stop) {
            const std::stop_callback on_stop(stop, [&] {
                try {
                    queued.wait(); // queued behind a task that only ends on stop
                } catch (const Cancelled&) {
                    queued_cancelled = true;
                }
                callback_ran.count_down();
            });
            started.count_down();
            callback_ran.wait(); // parked until on_stop ran: it cannot be unregistered first
        });
        pool.submit("b", std::nullopt, [&](const std::stop_token& stop) {
            started.count_down();
            wait_for_stop(stop);
        });
        started.wait();
        queued = pool.submit("b", std::nullopt, [](const std::stop_token&) {});
    }
    EXPECT_TRUE(queued_cancelled);
}

TEST(EngineInteractivePool, ShutdownStopsEveryWorkerBeforeJoiningAny) {
    std::latch both_stopped(2);
    std::latch both_started(3);
    {
        InteractivePool pool(2);
        for (const char* key : {"a", "b"}) {
            pool.submit(key, std::nullopt, [&](const std::stop_token& stop) {
                both_started.count_down();
                wait_for_stop(stop);
                both_stopped.arrive_and_wait(); // needs the other one stopped too
            });
        }
        both_started.arrive_and_wait();
    }
    SUCCEED(); // reaching here is the assertion: destruction did not deadlock
}

TEST(EngineInteractivePool, ReleasingFreeHeapsLeavesThePoolServing) {
    InteractivePool pool(2);
    pool.release_free_heaps();
    pool.release_free_heaps();
    bool ran = false;
    pool.submit("ws", std::nullopt, [&ran](const std::stop_token&) { ran = true; }).wait();
    EXPECT_TRUE(ran);
}

TEST(EngineInteractivePool, ZeroThreadsIsAnInvariantError) {
    EXPECT_THROW(InteractivePool{0}, ulsp::core::InvariantError);
}

} // namespace
