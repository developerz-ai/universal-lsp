// Property: for every compiled-in language(), extraction of input that nests or
// repeats without end never overflows the stack a thread has, and ends in the
// time a file may take with well-formed FileFacts. Every input is as small as
// each grammar gets to the end of, and nests on a stack to match: a parse cut
// short says nothing of the extractor. That one is cut short when asked is a
// test of its own. How much stack that is, and what a frame takes of it,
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
using test::repeated;

class Robustness : public test::EachLanguage {};

INSTANTIATE_TEST_SUITE_P(Languages, Robustness, ::testing::ValuesIn(builtin_ids()),
                         [](const auto& param_info) { return param_info.param; });

// Windows gives a thread 1 MiB, macOS 512 KiB, and Tier 3's walk may take 256 KiB of it
// (types::detail::kMaxWalkStack): what fits this one does not recurse on what a file nests.
#if defined(ULSP_CORE_ASAN)
constexpr std::size_t kStack = std::size_t{448} * 1024U; // redzones around every frame
#else
constexpr std::size_t kStack = std::size_t{320} * 1024U;
#endif

TEST_P(Robustness, DeepBrackets) {
    test::on_a_stack_of(kStack, [] {
        for (const std::string_view open : {"(", "[", "{", "<", "-", "!"}) {
            SCOPED_TRACE("nesting '" + std::string(open) + "'");
            expect_survives(language(), repeated(open, 1'000));
        }
        // Balanced: the tree really is that deep, not one long error. A hundred bytes of stack
        // for each level of what nearly every grammar nests, one or the other.
        constexpr std::size_t kDepth = 3'000;
        expect_survives(language(), repeated("(", kDepth) + "x" + repeated(")", kDepth));
        expect_survives(language(), repeated("[", kDepth) + "1" + repeated("]", kDepth));
        // Blocks: each a scope with all of those around it, and so slower.
        expect_survives(language(), repeated("{", 1'000) + repeated("}", 1'000));
    });
}

// Statements that never close: where tree-sitter's error recovery is slowest,
// so few of each.
TEST_P(Robustness, UnclosedStatements) {
    test::on_a_stack_of(kStack, [] {
        for (const std::string_view open :
             {"f(", "if x {\n", "def f():\n ", "function f() {", "<div>", "> "}) {
            SCOPED_TRACE("nesting '" + std::string(open) + "'");
            expect_survives(language(), repeated(open, 400));
        }
        // A member chain: every use has all of the chain before it as its
        // receiver. Facts that grow with its square are over what a file of this
        // size may have, from 260 names of this length on.
        expect_survives(language(), repeated("a_member_of_the_last.", 500));
    });
}

// Definitions in definitions: each one's qualified name holds every name above
// it. Names that long show what grows with the square 300 levels down.
void expect_nested_survives(const parse::Language& language, const std::string& before,
                            std::string_view after, std::string_view close) {
    const std::string open = before + std::string(39, 'n') + std::string(after);
    test::on_a_stack_of(kStack, [&] {
        SCOPED_TRACE("nested '" + open + "'");
        expect_survives(language, repeated(open, 500) + repeated(close, 500));
    });
}

TEST_P(Robustness, NestedFunctionsAndClasses) {
    expect_nested_survives(language(), "function f", "() {", "}");
    expect_nested_survives(language(), "class A", " {", "}");
}

TEST_P(Robustness, NestedNamespacesAndModules) {
    expect_nested_survives(language(), "namespace a", " {", "}");
    expect_nested_survives(language(), "module A", "\n", "end\n");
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

// tree-sitter does not finish this one in a minute (debug build).
TEST(RobustnessCorpus, AParseThatCannotFinishStopsWhenAsked) {
    for (const std::string_view id : {"cpp", "lua", "go"}) {
        SCOPED_TRACE("language " + std::string(id));
        test::expect_stops(test::language(id), repeated("def f():\n ", 20'000),
                           std::chrono::milliseconds{50});
    }
}

TEST_P(Robustness, LongLinesAndUnterminatedTokens) {
    test::on_a_stack_of(kStack, [] {
        expect_survives(language(), std::string(50'000, 'a'));
        expect_survives(language(), repeated("a ", 2'500));
        expect_survives(language(), repeated("\"", 2'501));
        expect_survives(language(), repeated("'", 2'501));
        expect_survives(language(), "/*" + std::string(sample()));
        expect_survives(language(), "\"" + std::string(sample()));
        expect_survives(language(), "`" + std::string(sample()));
        // A pass that goes back over all lines for each one shows at 50,000 and hides at 5,000.
        // CMake's own parser is one: 0.25 s for 5,000, 5 s for 20,000.
        expect_survives(language(), repeated("\n", language().id() == "cmake" ? 5'000 : 50'000));
    });
}

} // namespace
