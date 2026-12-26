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

/// Longer than a qualified name may be, once anything stands before it.
const std::string kLong(1'020, 'K');
/// So that the text with it is not taken for minified.
const std::string kLines(40, '\n');

std::string call_names(const extract::FileFacts& facts) {
    std::string out;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.context[r] == extract::RefContext::call) {
            const auto in = facts.refs.enclosing[r];
            out += std::string(facts.str(facts.refs.name[r])) + "<" +
                   (in == extract::kNone ? "" : std::string(facts.str(facts.defs.name[in]))) + " ";
        }
    }
    return out;
}

// Nor is a fixture whose name cannot be given a fixture called as its class.
TEST(HostileTextCorpus, AnUnnamedFixtureIsNone) {
    const auto fixtures = [](const std::string& name, const std::string& as = "") {
        const auto facts =
            test::extract("python", kLines +
                                        "import pytest\n\nclass Till:\n"
                                        "    @pytest.fixture" +
                                        as + "\n    def " + name + "(self):\n        return 1\n");
        std::string out;
        for (std::uint32_t t = 0; t < facts.tests.size(); ++t) {
            EXPECT_TRUE(extract::provides(facts.tests.kind[t]));
            out += std::string(facts.str(facts.tests.name[t])) + " " +
                   std::string(facts.str(facts.defs.name[facts.tests.def[t]])) + ";";
        }
        return out;
    };
    EXPECT_EQ(fixtures("drawer"), "drawer drawer;");
    EXPECT_EQ(fixtures(kLong), "");
    EXPECT_EQ(fixtures(kLong, "(name=\"drawer\")"), "");
}

// `super`, and `class Async < self`, ask for the name of the definition they stand in.
TEST(HostileTextCorpus, WhatAnUnnamedRubyClassInheritsIsNotAskedOfIt) {
    const auto refs = [](const std::string& name, const std::string& body) {
        const auto facts =
            test::extract("ruby", kLines + "class Shop::" + name + " < Till\n" + body + "end\n");
        std::string out = call_names(facts);
        for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
            if (facts.refs.context[r] == extract::RefContext::inherit) {
                out += "<" + std::string(facts.str(facts.refs.name[r]));
            }
        }
        return out;
    };
    const std::string pays = "  def pay\n    super\n  end\n";
    EXPECT_EQ(refs("Desk", pays), "pay<pay <Till");
    EXPECT_EQ(refs(kLong, pays), "<Till");
    const std::string async = "  class Async < self\n  end\n";
    EXPECT_EQ(refs("Desk", async), "<Till<Desk");
    EXPECT_EQ(refs(kLong, async), "<Till");
}

// One declaration of several names, some of which cannot be given: the others are, and what
// follows one that is not belongs to the class around.
TEST(HostileTextCorpus, AnUnnamedNameOfADeclarationLeavesTheOthers) {
    const auto owners = [](const std::string& first, const std::string& second,
                           const std::string& third) {
        return call_names(test::extract("swift", kLines + "class Till {\n  var " + first +
                                                     " = f(), " + second + " = g(),\n    " + third +
                                                     " = h()\n}\n"));
    };
    EXPECT_EQ(owners("a", "b", "c"), "f<a g<b h<c ");
    EXPECT_EQ(owners("a", kLong, "c"), "f<a g<Till h<c ");
    EXPECT_EQ(owners(kLong, "b", "c"), "f<Till g<b h<c ");
    EXPECT_EQ(owners("a", "b", kLong), "f<a g<b h<Till ");
    EXPECT_EQ(owners(kLong + "a", kLong + "b", kLong + "c"), "f<Till g<Till h<Till ");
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
