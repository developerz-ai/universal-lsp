// core::Confined: the value is for the work posted to its strand, and for nobody else.
#include "engine/core/confined.hpp"
#include "engine/core/error.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::core::BackgroundPool;
using ulsp::core::Confined;

template <class C>
concept GivesItsValue = requires(C& c) { c.value_; } || requires(C& c) { *c; } ||
                        requires(C& c) { c.value(); } || requires(C& c) { c.get(); };
static_assert(!GivesItsValue<Confined<std::string>>);

TEST(EngineConfined, WhatWaitsSeesAllThatWasPostedBefore) {
    BackgroundPool pool(4);
    Confined<std::vector<int>> numbers(pool, {});
    for (int i = 0; i < 1000; ++i) {
        numbers.post([i](std::vector<int>& all) { all.push_back(i); }); // no lock: the strand is it
    }
    EXPECT_EQ(numbers.run([](std::vector<int>& all) { return all.size(); }), 1000U);
    numbers.run([](std::vector<int>& all) { all.clear(); });
    EXPECT_TRUE(numbers.run([](const std::vector<int>& all) { return all.empty(); }));
}

TEST(EngineConfined, WhatThrowsThrowsInWhoeverWaits) {
    BackgroundPool pool(1);
    Confined<int> number(pool, 1);
    EXPECT_THROW(number.run([](int& n) {
        n = 2;
        throw ulsp::core::Cancelled("test", "as asked", "none");
    }),
                 ulsp::core::Cancelled);
    EXPECT_EQ(number.run([](int& n) { return n; }), 2) << "the strand goes on";
}

TEST(EngineConfined, TheValueDiesAfterTheWorkPosted) {
    BackgroundPool pool(2);
    std::vector<int> seen;
    {
        Confined<std::unique_ptr<int>> number(pool, std::make_unique<int>(7));
        for (int i = 0; i < 100; ++i) {
            number.post([&seen](const std::unique_ptr<int>& n) { seen.push_back(*n); });
        }
    }
    EXPECT_EQ(seen, std::vector<int>(100, 7));
}

} // namespace
