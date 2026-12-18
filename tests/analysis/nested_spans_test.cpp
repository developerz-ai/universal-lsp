// NestedSpans: the innermost of properly nested spans that holds a position,
// asked in source order, in work linear in spans and questions.
#include "../../analysis/src/extract/nested_spans.hpp"

#include <gtest/gtest.h>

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

} // namespace
