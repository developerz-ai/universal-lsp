// Property: for every compiled-in language(), extraction of input that nests or
// repeats without end never overflows the stack a thread has, and comes back
// within a budget: with well-formed FileFacts, or cancelled where tree-sitter
// itself needed longer. How much stack that is, and what a frame takes of it,
// differs by system: the macOS and Windows cells of a pull request run this
// suite. Hostile input of every other kind is hostile_text_test.cpp's. The
// sanitizer lane runs both; fuzz_extract is the open-ended version
// (`bin/check --deep`).
#include "hostile_text.hpp"
#include "small_stack.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using test::builtin_ids;
using test::expect_survives;
using test::kParseAnything;
using test::repeated;

class Robustness : public test::EachLanguage {};

INSTANTIATE_TEST_SUITE_P(Languages, Robustness, ::testing::ValuesIn(builtin_ids()),
                         [](const auto& param_info) { return param_info.param; });

TEST_P(Robustness, DeepBrackets) {
    constexpr std::size_t kDepth = 1'000;
    for (const std::string_view open : {"(", "[", "{", "<", "-", "!"}) {
        SCOPED_TRACE("nesting '" + std::string(open) + "'");
        expect_survives(language(), repeated(open, kDepth));
    }
    // Balanced: the tree really is that deep, not one long error.
    expect_survives(language(), repeated("(", kDepth) + "x" + repeated(")", kDepth));
    expect_survives(language(), repeated("{", kDepth) + repeated("}", kDepth));
    expect_survives(language(), repeated("[", kDepth) + "1" + repeated("]", kDepth));
}

// Statements that never close: where tree-sitter's error recovery is slowest,
// so few of each.
TEST_P(Robustness, UnclosedStatements) {
    for (const std::string_view open :
         {"f(", "if x {\n", "def f():\n ", "function f() {", "<div>", "> "}) {
        SCOPED_TRACE("nesting '" + std::string(open) + "'");
        expect_survives(language(), repeated(open, 400));
    }
    // A member chain: every use has all of the chain before it as its
    // receiver. Long enough for facts that grow with its square to show.
    expect_survives(language(), repeated("a.", 1'000));
}

// Definitions in definitions: each one's qualified name holds every name
// above it. Deep enough for names that grow with the square to show.
void expect_nested_survives(const parse::Language& language, std::string_view open,
                            std::string_view close) {
    SCOPED_TRACE("nested '" + std::string(open) + "'");
    expect_survives(language, repeated(open, 3'000) + repeated(close, 3'000));
}

TEST_P(Robustness, NestedFunctionsAndClasses) {
    expect_nested_survives(language(), "function f() {", "}");
    expect_nested_survives(language(), "class A {", "}");
}

TEST_P(Robustness, NestedNamespacesAndModules) {
    expect_nested_survives(language(), "namespace a {", "}");
    expect_nested_survives(language(), "module A\n", "end\n");
}

// Found on Windows, where a thread has 1 MiB of stack: `""""...` in Lua is
// 5 000 chained calls, and Tier 3 followed them 200 levels down, each level
// frames of several kilobytes in a debug build. The walk is bounded in bytes
// now (types::detail::kMaxWalkStack, 256 KiB), whatever a frame costs. Here
// the same shapes run on a stack that bound fits and little else does: where
// frames are large (a sanitizer's, Windows' own 1 MiB without one) the old
// depth overflows it, and anywhere, so does a new walk that recurses on what
// the input nests.
TEST(RobustnessCorpus, DeepExpressionsFitASmallStack) {
#if defined(ULSP_CORE_ASAN)
    constexpr std::size_t kStack = std::size_t{448} * 1024U; // redzones around every frame
#else
    constexpr std::size_t kStack = std::size_t{320} * 1024U;
#endif
    test::on_a_stack_of(kStack, [] {
        for (const std::string_view id : {"lua", "typescript", "python", "java"}) {
            SCOPED_TRACE("language " + std::string(id));
            const auto& language = test::language(id);
            expect_survives(language, repeated("\"", 2'001)); // Lua: 1 000 chained calls
            expect_survives(language, repeated("f(", 1'000) + "x" + repeated(")", 1'000));
            expect_survives(language, "x = a" + repeated(".b()", 1'000) + "\n");
            expect_survives(language, "x = " + repeated("[", 1'000) + repeated("]", 1'000) + "\n");
        }
    });
}

// tree-sitter does not finish this one in a minute (debug build). With or
// without facts, it is back when the budget ends.
TEST(RobustnessCorpus, AParseThatCannotFinishStopsWhenAsked) {
    for (const std::string_view id : {"cpp", "lua", "go"}) {
        SCOPED_TRACE("language " + std::string(id));
        expect_survives(test::language(id), repeated("def f():\n ", 20'000), kParseAnything,
                        std::chrono::seconds{1});
    }
}

TEST_P(Robustness, LongLinesAndUnterminatedTokens) {
    {
        expect_survives(language(), std::string(50'000, 'a'));
        expect_survives(language(), repeated("a ", 10'000));
        expect_survives(language(), repeated("\"", 10'001));
        expect_survives(language(), repeated("'", 10'001));
        expect_survives(language(), "/*" + std::string(sample()));
        expect_survives(language(), "\"" + std::string(sample()));
        expect_survives(language(), "`" + std::string(sample()));
        expect_survives(language(), repeated("\n", 50'000));
    }
}

} // namespace
