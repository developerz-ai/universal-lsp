#include "engine/core/strand.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdlib>
#include <functional>
#include <memory>
#include <new>
#include <numeric>
#include <thread>
#include <vector>

namespace {

/// Allocations this thread may still make before one throws; negative: never.
/// Per thread, so the pool's workers allocate normally.
thread_local int allocations_until_failure = -1;

void fail_allocation_after(int allocations) {
    allocations_until_failure = allocations;
}

} // namespace

// Replaced for this test binary only, to inject `std::bad_alloc` at a chosen point.
void* operator new(std::size_t size) {
    if (allocations_until_failure == 0) {
        allocations_until_failure = -1;
        throw std::bad_alloc();
    }
    if (allocations_until_failure > 0) {
        --allocations_until_failure;
    }
    if (void* memory = std::malloc(size == 0 ? 1 : size)) {
        return memory;
    }
    throw std::bad_alloc();
}

// Every non-array, unaligned form goes through malloc/free, so a sanitizer
// never sees one form allocate and another free.
void* operator new(std::size_t size, const std::nothrow_t& /*tag*/) noexcept {
    return std::malloc(size == 0 ? 1 : size);
}

void operator delete(void* memory, const std::nothrow_t& /*tag*/) noexcept {
    std::free(memory);
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}

void operator delete(void* memory, std::size_t /*size*/) noexcept {
    std::free(memory);
}

namespace {

using ulsp::core::BackgroundPool;
using ulsp::core::Strand;
using ulsp::core::TaskHandle;

TEST(EngineStrand, RunsInPostOrderOneAtATime) {
    BackgroundPool pool(4);
    std::vector<int> order;
    std::atomic<int> in_flight{0};
    std::atomic<int> overlap{0};
    {
        Strand strand(pool);
        for (int i = 0; i < 2000; ++i) {
            strand.post([&, i] {
                if (in_flight.fetch_add(1) != 0) {
                    overlap.fetch_add(1);
                }
                order.push_back(i); // unsynchronised on purpose: the strand is the lock
                in_flight.fetch_sub(1);
            });
        }
    } // destruction waits for every posted item
    std::vector<int> expected(2000);
    std::iota(expected.begin(), expected.end(), 0);
    EXPECT_EQ(order, expected);
    EXPECT_EQ(overlap.load(), 0);
}

TEST(EngineStrand, PostsFromManyThreadsAllRunSerially) {
    BackgroundPool pool(4);
    int counter = 0; // unsynchronised on purpose
    {
        Strand strand(pool);
        std::vector<std::jthread> posters;
        for (int t = 0; t < 4; ++t) {
            posters.emplace_back([&] {
                for (int i = 0; i < 500; ++i) {
                    strand.post([&] { ++counter; });
                }
            });
        }
    }
    EXPECT_EQ(counter, 2000);
}

TEST(EngineStrand, AcceptsMoveOnlyWork) {
    BackgroundPool pool(1);
    int seen = 0;
    {
        Strand strand(pool);
        auto value = std::make_unique<int>(42);
        strand.post([&seen, value = std::move(value)] { seen = *value; });
    }
    EXPECT_EQ(seen, 42);
}

TEST(EngineStrand, DestroyingAnIdleStrandDoesNotBlock) {
    BackgroundPool pool(1);
    const Strand strand(pool);
}

TEST(EngineStrand, SelfRepostingWorkYieldsThePoolToQueuedJobs) {
    BackgroundPool pool(1); // one worker: the other job runs only if the drain yields
    constexpr int give_up = 100'000;
    std::atomic<bool> other_ran{false};
    int reposts = 0;
    TaskHandle other;
    std::function<void()> again; // outlives the strand: queued copies call it
    {
        Strand strand(pool);
        again = [&] {
            if (!other_ran.load() && ++reposts < give_up) {
                strand.post(again);
            }
        };
        strand.post([&] {
            other = pool.submit(0, [&](const std::stop_token&) { other_ran = true; });
            again();
        });
    }
    other.wait();
    EXPECT_LT(reposts, give_up) << "the strand kept the only worker until it gave up";
}

TEST(EngineStrand, AFailedAllocationInPostNeverStrandsTheQueue) {
    int failures = 0;
    // Fail the k-th allocation of one post(), for every k that post makes.
    for (int k = 0; k < 64; ++k) {
        BackgroundPool pool(1);
        bool ran = false;
        {
            Strand strand(pool);
            fail_allocation_after(k);
            try {
                strand.post([] {});
            } catch (const std::bad_alloc&) {
                ++failures;
            }
            fail_allocation_after(-1);
            strand.post([&ran] { ran = true; });
        }
        EXPECT_TRUE(ran) << "allocation " << k << " failed and the next post never ran";
    }
    EXPECT_GT(failures, 0) << "the injection never fired";
}

TEST(EngineStrandDeathTest, DestroyingAUsedStrandOnItsOwnPoolIsFatalNotADeadlock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH(
        {
            BackgroundPool pool(1);
            pool.submit(0,
                        [&pool](const std::stop_token&) {
                            Strand strand(pool);
                            strand.post([] {});
                        })
                .wait();
        },
        "destroyed on a worker of the pool it runs");
}

} // namespace
