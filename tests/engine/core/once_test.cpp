// core::Once: std::call_once's contract, held without an exception crossing the C
// library (engine/core/once.hpp says what that did to the published binaries).
#include "engine/core/once.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <stdexcept>
#include <thread>
#include <vector>

namespace ulsp::core {
namespace {

struct Failed : std::exception {};

TEST(Once, RunsOnceAndEveryCallerSeesItsEffect) {
    for (int round = 0; round < 50; ++round) {
        Once once;
        int value = 0; // not atomic: `call` must publish it
        std::atomic<int> runs{0};
        std::vector<std::jthread> callers;
        for (int i = 0; i < 8; ++i) {
            callers.emplace_back([&] {
                once.call([&] {
                    value = 7;
                    ++runs;
                });
                EXPECT_EQ(value, 7);
            });
        }
        callers.clear();
        EXPECT_EQ(runs.load(), 1);
    }
}

TEST(Once, AThrowReachesThatCallerAndTheNextOneTriesAgain) {
    Once once;
    EXPECT_THROW(once.call([] { throw Failed(); }), Failed);
    int runs = 0;
    once.call([&] { ++runs; });
    once.call([&] { ++runs; });
    EXPECT_EQ(runs, 1);
}

TEST(Once, AThrowWakesTheCallersThatWaitedForIt) {
    for (int round = 0; round < 50; ++round) {
        Once once;
        std::atomic<int> attempts{0};
        std::atomic<int> failures{0};
        std::vector<std::jthread> callers;
        for (int i = 0; i < 8; ++i) {
            callers.emplace_back([&] {
                try {
                    once.call([&] {
                        if (attempts.fetch_add(1) < 3) {
                            throw Failed();
                        }
                    });
                } catch (const Failed&) {
                    ++failures;
                }
            });
        }
        callers.clear(); // a lost wake-up would hang here
        EXPECT_EQ(attempts.load(), 4);
        EXPECT_EQ(failures.load(), 3);
    }
}

} // namespace
} // namespace ulsp::core
