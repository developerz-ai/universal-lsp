#include "engine/core/strand.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <numeric>
#include <thread>
#include <vector>

namespace {

using ulsp::core::BackgroundPool;
using ulsp::core::Strand;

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

} // namespace
