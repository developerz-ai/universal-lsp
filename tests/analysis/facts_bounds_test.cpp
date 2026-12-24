// Bounds on what a file can make its facts hold, and the check the robustness
// suite reads UTF-8 with.
#include "facts_invariants.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;

// A class whose name cannot be given (its qualified name would pass the
// longest one kept) takes what it holds with it: its method is not the
// enclosing function's.
TEST(HostileTextCorpus, WhatAnUnnamedDefinitionHoldsIsNotGivenToItsGrandparent) {
    const std::string long_name(1'020, 'K');
    const std::string text = "function outer() {\n  class " + long_name +
                             " {\n    run() { return 1; }\n  }\n  function kept() {}\n}\n"
                             "class Short { run() {} }\n";
    const auto facts = test::extract("javascript", text);
    std::vector<std::string> names;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        names.emplace_back(facts.str(facts.defs.qualified_name[d]));
    }
    std::ranges::sort(names);
    EXPECT_EQ(names, (std::vector<std::string>{"Short", "Short.run", "outer", "outer.kept"}));
}

TEST(HostileTextCorpus, TheUtf8CheckTakesScalarValuesOnly) {
    for (const std::string_view good : {"", "a", "caf\xC3\xA9", "\xE2\x82\xAC", "\xED\x9F\xBF",
                                        "\xEE\x80\x80", "\xF0\x9F\x98\x80", "\xF4\x8F\xBF\xBF"}) {
        EXPECT_TRUE(test::valid_utf8(good)) << good;
    }
    // A lone continuation, a truncated lead, overlong forms of every length, a
    // surrogate, past U+10FFFF, bytes no encoding has.
    for (const std::string_view bad :
         {"\x80", "\xF0\x9F", "\xC0\x80", "\xC1\xBF", "\xE0\x80\x80", "\xE0\x9F\xBF",
          "\xF0\x80\x80\x80", "\xF0\x8F\xBF\xBF", "\xED\xA0\x80", "\xED\xBF\xBF",
          "\xF4\x90\x80\x80", "\xF5\x80\x80\x80", "\xFF", "a\xE2\x82"}) {
        EXPECT_FALSE(test::valid_utf8(bad)) << "bytes of length " << bad.size();
    }
}

} // namespace
