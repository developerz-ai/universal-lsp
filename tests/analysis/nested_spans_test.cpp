// NestedSpans: the innermost of properly nested spans that holds a position,
// asked in source order, in work linear in spans and questions.
#include "../../analysis/src/extract/nested_spans.hpp"
#include "../../analysis/src/extract/ruby_examples.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {

using ulsp::analysis::extract::Span;
using ulsp::analysis::extract::detail::NestedSpans;

TEST(NestedSpans, AnswersTheInnermostHolder) {
    // [0 [10 20) [30 [40 50) 60) 100)
    const std::vector<Span> spans{{30, 60}, {0, 100}, {40, 50}, {10, 20}};
    NestedSpans nested(spans);
    EXPECT_EQ(nested.innermost(5, 6), (Span{0, 100}));
    EXPECT_EQ(nested.innermost(12, 14), (Span{10, 20}));
    EXPECT_EQ(nested.innermost(25, 26), (Span{0, 100}));
    EXPECT_EQ(nested.innermost(45, 46), (Span{40, 50}));
    EXPECT_EQ(nested.innermost(55, 56), (Span{30, 60}));
    EXPECT_EQ(nested.innermost(99, 100), (Span{0, 100}));
    EXPECT_FALSE(nested.innermost(100, 101).has_value());
}

TEST(NestedSpans, NoneHoldsWhatIsBesideThem) {
    const std::vector<Span> spans{{10, 20}};
    NestedSpans nested(spans);
    EXPECT_FALSE(nested.innermost(0, 5).has_value());
    EXPECT_FALSE(nested.innermost(15, 25).has_value()) << "begins inside, ends past it";
    EXPECT_FALSE(nested.innermost(30, 35).has_value());
}

// 10,000 blocks side by side, one question in each: about one check per span
// and question, never one per span per question.
TEST(NestedSpans, WorkIsLinearInSpansAndQuestions) {
    const auto checks = [](std::uint32_t blocks) {
        std::vector<Span> spans;
        for (std::uint32_t i = 0; i < blocks; ++i) {
            spans.push_back({i * 10, i * 10 + 8});
        }
        NestedSpans nested(spans);
        for (std::uint32_t i = 0; i < blocks; ++i) {
            EXPECT_TRUE(nested.innermost(i * 10 + 2, i * 10 + 4).has_value());
        }
        return nested.checks();
    };
    EXPECT_LE(checks(10'000), 4U * 10'000U);
}

// `described_class` in 10,000 example groups beside each other, and in as many each in the one
// before it, where every group is asked again once those in it have ended.
TEST(DescribedClasses, WorkIsLinearInGroupsAndQuestions) {
    using ulsp::analysis::extract::detail::Described;
    using ulsp::analysis::extract::detail::DescribedClasses;
    constexpr std::uint32_t groups = 10'000;
    std::vector<Described> beside;
    std::vector<Described> nested;
    for (std::uint32_t i = 0; i < groups; ++i) {
        beside.push_back({{i * 10, i * 10 + 8}, std::to_string(i)});
        nested.push_back({{i, 3 * groups - i}, std::to_string(i)});
    }
    DescribedClasses in_order(beside);
    DescribedClasses inwards(nested);
    for (std::uint32_t i = 0; i < groups; ++i) {
        ASSERT_EQ(in_order.at(i * 10 + 2), std::to_string(i));
        ASSERT_EQ(in_order.at(i * 10 + 9), "");
        ASSERT_EQ(inwards.at(i), std::to_string(i));
    }
    for (std::uint32_t i = groups; i-- > 0;) {
        ASSERT_EQ(inwards.at(3 * groups - i - 1), std::to_string(i));
    }
    EXPECT_LE(in_order.checks(), 4U * groups);
    EXPECT_LE(inwards.checks(), 6U * groups);
}

TEST(Holders, EveryRegionAroundEachItemLowestFirst) {
    // [0 [10 20) 30) [40 50) and an empty one; the items in source order.
    const std::vector<Span> regions{{40, 50}, {10, 20}, {0, 30}, {}};
    const std::vector<Span> items{{5, 6}, {12, 14}, {12, 25}, {35, 36}, {41, 50}};
    const auto found = ulsp::analysis::extract::detail::holders(regions, items).of;
    using Indexes = std::vector<std::uint32_t>;
    EXPECT_EQ(found, (std::vector<Indexes>{{2}, {1, 2}, {2}, {}, {0}}));
}

// 10,000 regions side by side, one item in each: a region that has ended is let
// go of before the next opens, never looked at again for every item after it.
TEST(Holders, WorkIsLinearInRegionsAndItems) {
    std::vector<Span> regions;
    std::vector<Span> items;
    for (std::uint32_t i = 0; i < 10'000; ++i) {
        regions.push_back({i * 10, i * 10 + 8});
        items.push_back({i * 10 + 2, i * 10 + 4});
    }
    const auto found = ulsp::analysis::extract::detail::holders(regions, items);
    EXPECT_EQ(found.of.back(), std::vector<std::uint32_t>{9'999});
    EXPECT_LE(found.checks, 4U * 10'000U);
}

} // namespace
