// A guess to a namesake explains no use away: whoever asks for another symbol of the name
// still hears of the place (issue #382).
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <set>
#include <string>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

class NameGuesses : public NameUses {};

// The type of `api` is the cast's `any`, and the only class assigned to it is a guess.
TEST_F(NameGuesses, OneGuessToANamesake) {
    load({{"a.ts", "class First { run() { return 1; } }\nclass Second { run() { return 2; } }\n"
                   "export function go() {\n  let api: any = (() => new First())();\n"
                   "  api.run();\n  api = new Second();\n}\n"}});
    EXPECT_EQ(told("First.run"), (Lines{"a.ts:5"}));
}

// The guesses of a call are the methods of the name. A field may hold the function too.
TEST_F(NameGuesses, AFieldThatHoldsAFunction) {
    load({{"a.js", "class Page {\n  run = pick;\n}\n"
                   "class First { run() { return 1; } }\nclass Second { run() { return 2; } }\n"
                   "export function go(page) {\n  page.run();\n}\n"}});
    EXPECT_TRUE(told("Page.run").contains("a.js:7"));
}

// Past the cap on candidates a reference nothing proves has no edge at all. The proven one
// beside it, in the same function, is no word on it.
TEST_F(NameGuesses, ANameWithMoreDefinitionsThanCandidates) {
    std::string text = "class First:\n    def run(self):\n        return 1\n\n\n"
                       "def go(far):\n    First().run()\n    far.get().run()\n\n\n";
    for (int i = 0; i < 40; ++i) {
        text += "class C" + std::to_string(i) + ":\n    def run(self):\n        return 1\n\n\n";
    }
    load({{"a.py", text}});
    EXPECT_TRUE(told("C7.run").contains("a.py:8"));
    const auto sites = indexer::settled_sites(*snap_, node("First.run"), {.root = repo()});
    const auto on = [&](std::uint32_t line) {
        return std::ranges::find(sites, line, &indexer::ReferenceSite::line);
    };
    ASSERT_NE(on(6), sites.end());
    EXPECT_TRUE(on(7) == sites.end() || !on(7)->certain) << "far.get().run() is not proven";
}

// Two calls that pass two texts are still one way to write it: the edge of the function speaks for
// both, and no other `run` hears of them.
TEST_F(NameGuesses, WhatACallPassesMakesNoOtherWayToWriteIt) {
    std::string others;
    for (int i = 0; i < 40; ++i) {
        others += "export class C" + std::to_string(i) + " { run() {} }\n";
    }
    load({{"others.ts", others},
          {"find.ts", "export class Row { run() {} }\n"
                      "export function find(at: string): Row { return new Row(); }\n"},
          {"a.ts", "import { find } from './find';\nexport function go() {\n"
                   "  find('a').run();\n  find('b').run();\n}\n"}});
    EXPECT_EQ(told("C7.run"), Lines{});
    EXPECT_EQ(told("Row.run"), (Lines{"a.ts:3", "a.ts:4"}));
}

// Counter-example: a proven edge does say what the call means.
TEST_F(NameGuesses, AProofToANamesakeExplains) {
    load({{"a.ts", "class First { run() { return 1; } }\nclass Second { run() { return 2; } }\n"
                   "export function go(api: Second) {\n  api.run();\n}\n"}});
    EXPECT_EQ(told("First.run"), Lines{});
    EXPECT_EQ(told("Second.run"), (Lines{"a.ts:4"}));
}

} // namespace
} // namespace ulsp::test
