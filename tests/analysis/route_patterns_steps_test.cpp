// What asking whether a file may hold a route costs, in steps (steps.hpp).
#include "analysis/parse/route_patterns.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

// A chain of calls is read once, forwards, not again from each of its words.
TEST(RoutePatternSteps, ALongChainIsReadOnce) {
    ulsp::analysis::parse::RouteText text;
    text.need("@.get (\"/");
    const auto cost = [&](int words) {
        std::string chain = "obj";
        for (int i = 0; i < words; ++i) {
            chain += ".get";
        }
        return ulsp::test::steps_of([&] { EXPECT_FALSE(text.found_in(chain)); });
    };
    EXPECT_LE(ulsp::test::growth(cost, 200), ulsp::test::linear);
}

} // namespace
