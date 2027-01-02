// What tree-sitter's error recovery had no end for, and what ended the thread it ran on. See
// cmake/patches/tree-sitter-recovery.cmake.
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/time_limit.hpp"
#include "held_clock.hpp"
#include "small_stack.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using namespace std::chrono_literals;

parse::ParseRequest request(std::string_view id, std::string_view text) {
    return {.language = test::language(id).ts_language(),
            .bytes = text,
            .old_tree = nullptr,
            .included_ranges = {}};
}

// Error recovery made a version of the parse that stood where it had begun, and began again with
// that one. A comma that is missing and a bracket of the wrong kind are enough.
TEST(ErrorRecovery, HalfTypedCodeComesToAnEnd) {
    constexpr std::string_view texts[] = {
        "const c = { t: r ho = { t: p ]",
        "const c = { t: r ho = { t: p ]\n}\nexport function after() { return 1; }\n",
        "function f() {\n  const c = { t: r ho = { t: p ]\n}\n",
        "const routes = {\n  home: page title = { text: value ]\n",
        "rt T={n:n={n:t]",
        "c={t:r ho={t:p]",
        // As TSX alone. The second is what a fuzzer found: 5 GB after ten minutes.
        "[{d/1:2:1e,2:",
        "{\"\"\"\"\"\"\":k:i\xf4",
        "({s:{e/d:?g\"e\" ",
        "<g r\"f=[f}t{({()e",
    };
    for (const std::string_view id : {"typescript", "tsx"}) {
        for (const auto text : texts) {
            SCOPED_TRACE(std::string(id) + ": " + std::string(text));
            const test::HeldClock clock(10ms); // a look at it is a hundred steps of the parser
            EXPECT_TRUE(parse::parse(request(id, text), {}).has_value());
        }
    }
}

TEST(ErrorRecovery, WhatStandsAroundHalfTypedCodeIsRead) {
    const parse::TimeLimit limit(parse::kMaxFileTime);
    const auto facts = test::extract("typescript", "export function before() {}\n"
                                                   "const c = { t: r ho = { t: p ]\n"
                                                   "export function after() {}\n"
                                                   "export class Late {\n  go() {}\n}\n");
    EXPECT_NE(test::find_def(facts, "before"), extract::kNone);
    // One function alone is taken for a part of the object, as behind `const c = { t: r` too.
    EXPECT_NE(test::find_def(facts, "after"), extract::kNone);
    EXPECT_NE(test::find_def(facts, "Late"), extract::kNone);
}

// An object or a block with a label: two ways to read each level, which meet again behind it. What
// let go of them called itself for the second one. 33 KB of this ended the published Linux binary.
TEST(ErrorRecovery, TwoWaysToReadEachLevelTakeNoStack) {
    std::string text;
    for (std::size_t i = 0; i < 10'000; ++i) {
        text += "{ a:\n";
    }
    for (const std::string_view id : {"javascript", "typescript", "tsx"}) {
        SCOPED_TRACE(id);
        // macOS gives a thread this much.
        test::on_a_stack_of(std::size_t{512} * 1024U,
                            [&] { EXPECT_TRUE(parse::parse(request(id, text), {}).has_value()); });
    }
}

} // namespace
