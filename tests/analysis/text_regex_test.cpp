// The regexes of a query are asked of a file's text, and a name in it is as long as its author
// likes. libstdc++ matches with a function that calls itself for each character: a constant of
// 5,400 characters took the published Linux binary down, whose threads have 1 MiB of stack.
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/core/error.hpp"
#include "small_stack.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using parse::CompiledQuery;

constexpr std::size_t kStack = std::size_t{1} << 20U;
constexpr std::size_t kLong = 20'000;

const TSLanguage* python() {
    return test::language("python").ts_language();
}

/// How many of the names assigned in `text` are what `asks` asks for, `#match?` or its opposite.
std::size_t matching(std::string_view regex, std::string_view text,
                     const std::string& asks = "#match?") {
    const CompiledQuery query(python(),
                              "((assignment left: (identifier) @name) (" + asks + " @name \"" +
                                  std::string(regex) + "\"))",
                              "test query");
    const auto tree = parse::parse(
        {.language = python(), .bytes = text, .old_tree = nullptr, .included_ranges = {}}, {});
    std::size_t found = 0;
    (void)parse::run_query(query, ts_tree_root_node(tree.value().get()), text, {},
                           [&](const parse::Match&) { ++found; });
    return found;
}

TEST(TextRegex, AsksALongNameWithoutAStackAsDeep) {
    test::on_a_stack_of(kStack, [] {
        const std::string name(kLong, 'A');
        EXPECT_EQ(matching("^[A-Z][A-Z_0-9]*$", name + " = 1\n"), 1U);
        EXPECT_EQ(matching("^[A-Z][A-Z_0-9]*$", name + "a = 1\n"), 0U) << "its end counts";
        EXPECT_EQ(matching("^([A-Z]|_)+$", name + "_ = 1\n"), 1U) << "a loop of more than one step";
    });
}

TEST(TextRegex, StripsAndCutsALongNameWithoutAStackAsDeep) {
    test::on_a_stack_of(kStack, [] {
        const CompiledQuery query(python(), R"(((identifier) @name (#strip! @name "^.*\\.|_+$")))",
                                  "test query");
        const auto capture = query.capture_id("name");
        const std::string text = std::string(kLong, 'a') + ".name" + std::string(kLong, '_');
        EXPECT_EQ(query.strip(0, capture, text), "name");
        const auto cut = query.cut(0, capture, text);
        EXPECT_EQ(cut.front, kLong + 1);
        EXPECT_EQ(cut.back, kLong);
    });
}

TEST(TextRegex, AnswersTheSameForNamesOfEveryLength) {
    for (std::size_t length = 250; length <= 262; ++length) {
        SCOPED_TRACE(length);
        const std::string name(length, 'A');
        EXPECT_EQ(matching("^[A-Z]+$", name + " = 1\n"), 1U);
        EXPECT_EQ(matching("^[A-Z]+$", name + "a = 1\n"), 0U);
        EXPECT_EQ(matching("[a-z]$", name + "a = 1\n"), 1U);
    }
}

// To look back at what a group matched takes the function that calls itself. A pattern that does is
// asked of a short text, and is taken for no match of a long one.
TEST(TextRegex, LooksBackInAShortText) {
    test::on_a_stack_of(kStack, [] {
        EXPECT_EQ(matching(R"(^(a+)_\\1$)", "aa_aa = 1\naa_a = 1\n"), 1U);
        EXPECT_EQ(matching(R"(^([a-z])\\1*$)", std::string(256, 'a') + " = 1\n"), 1U);
        EXPECT_EQ(matching(R"(^([a-z])\\1*$)", std::string(257, 'a') + " = 1\n"), 0U);
        EXPECT_EQ(matching(R"(^([a-z])\\1*$)", std::string(kLong, 'a') + " = 1\n"), 0U);
        EXPECT_EQ(matching(R"(^a\\\\?1?a$)", "aa = 1\n"), 1U) << "a backslash, and then a one";
    });
}

// Nor is a long one taken for what the pattern is not: a query that asks for either has none.
TEST(TextRegex, SaysNothingOfALongTextThatItWouldHaveToLookBackIn) {
    const std::string asks = "#not-match?";
    const auto one = R"(^([a-z])\\1*$)";
    EXPECT_EQ(matching(one, "aab = 1\n", asks), 1U);
    EXPECT_EQ(matching(one, std::string(256, 'a') + " = 1\n", asks), 0U);
    EXPECT_EQ(matching(one, std::string(257, 'a') + " = 1\n", asks), 0U);
    EXPECT_EQ(matching(one, std::string(256, 'a') + "b = 1\n", asks), 0U);
    EXPECT_EQ(matching("^a+$", std::string(257, 'a') + "b = 1\n", asks), 1U) << "it looks not back";
}

// Whoever wrote it is told which pattern of which query it is.
TEST(TextRegex, NamesThePatternThatIsNone) {
    try {
        (void)matching("^(a$", "aa = 1\n");
        FAIL() << "compiled";
    } catch (const ulsp::core::ConfigError& error) {
        const std::string said = error.what();
        EXPECT_NE(said.find("test query"), std::string::npos) << said;
        EXPECT_NE(said.find("'^(a$'"), std::string::npos) << said;
    }
}

} // namespace
