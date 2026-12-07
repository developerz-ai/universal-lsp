#include "analysis/extract/skip_policy.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::analysis::extract::classify;
using ulsp::analysis::extract::SkipPolicy;
using ulsp::analysis::extract::SkipReason;

TEST(SkipPolicy, ParsesOrdinarySource) {
    EXPECT_EQ(classify("def f():\n    return 1\n"), SkipReason::none);
    EXPECT_EQ(classify(""), SkipReason::none);
}

TEST(SkipPolicy, SkipsOverOneMebibyte) {
    EXPECT_EQ(classify(std::string(std::size_t{1} << 20, '\n')), SkipReason::none);
    EXPECT_EQ(classify(std::string((std::size_t{1} << 20) + 1, '\n')), SkipReason::too_large);
}

TEST(SkipPolicy, MinifiedNeedsALongLineAndALongAverage) {
    const std::string long_line(5000, 'x');
    EXPECT_EQ(classify(long_line), SkipReason::minified);
    // One generated table line in an otherwise normal file still parses.
    std::string mixed = long_line + "\n";
    for (int i = 0; i < 200; ++i) {
        mixed += "short line\n";
    }
    EXPECT_EQ(classify(mixed), SkipReason::none);
}

TEST(SkipPolicy, NulByteMeansBinary) {
    using namespace std::string_literals;
    EXPECT_EQ(classify("ELF\0\1\2"s), SkipReason::binary);
}

TEST(SkipPolicy, LimitsAreConfigurable) {
    EXPECT_EQ(classify("abcdef", SkipPolicy{.max_bytes = 3,
                                            .minified_line_bytes = 1000,
                                            .minified_average_line = 200}),
              SkipReason::too_large);
}

} // namespace
