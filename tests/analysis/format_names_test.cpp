// The names a Rust format string reads (parse/format_names.hpp).
#include "analysis/parse/format_names.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace {

using ulsp::analysis::parse::format_names;

/// Each name found, at the place it says.
std::vector<std::string> names(std::string_view text) {
    std::vector<std::string> out;
    for (const auto& read : format_names(text)) {
        EXPECT_EQ(text.substr(read.begin, read.name.size()), read.name);
        out.emplace_back(read.name);
    }
    return out;
}

using Names = std::vector<std::string>;

TEST(FormatNames, OfAPlaceholderAndOfItsWidth) {
    EXPECT_EQ(names("\"{LIMIT}\""), (Names{"LIMIT"}));
    EXPECT_EQ(names("{a:?} {b:>width$.digits$} { c }"), (Names{"a", "b", "width", "digits", "c"}));
    EXPECT_EQ(names("{:>width$}"), (Names{"width"}));
    EXPECT_EQ(names("{größe}😀{x}"), (Names{"größe", "x"}));
}

TEST(FormatNames, NoneOfABraceANumberOrBrokenText) {
    EXPECT_EQ(names("{{LIMIT}} {} {0} {0:>1$} {:?} LIMIT"), Names{});
    EXPECT_EQ(names("{a.b} {a + 1} {a"), Names{});
    EXPECT_EQ(names("{"), Names{});
    EXPECT_EQ(names("{ "), Names{});
    EXPECT_EQ(names("{a {b}"), (Names{"b"}));
    EXPECT_EQ(names("{{{a}}}"), (Names{"a"}));
}

} // namespace
