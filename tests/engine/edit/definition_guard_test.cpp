// The one check of every edit that is written: what it does to the definitions it is not about
// (edit/definition_guard.hpp), whoever planned it. The edits here are planned wrong on purpose.
#include "analysis/parse/language_registry.hpp"
#include "engine/edit/definition_guard.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace {

using ulsp::analysis::extract::kNone;
using ulsp::analysis::parse::LanguageRegistry;
using ulsp::edit::Aim;
using ulsp::edit::TextEdit;

struct Told {
    std::string_view language;
    std::string text;
    std::string_view aim; // the definition the edit is about; empty: none

    std::uint32_t row(const ulsp::edit::Definitions& in) const {
        for (std::uint32_t row = 0; row < in.facts.defs.size(); ++row) {
            if (!aim.empty() && in.facts.str(in.facts.defs.name[row]) == aim) {
                return row;
            }
        }
        EXPECT_TRUE(aim.empty()) << "no definition " << aim;
        return kNone;
    }

    /// The edit that puts `with` in the place of `what`; each harm as `name: change`.
    std::vector<std::string> harm(std::string_view what, std::string with,
                                  bool beside = false) const {
        const auto& languages = LanguageRegistry::builtin();
        const auto& rules = *languages.find(language);
        const auto row_of_aim = row(ulsp::edit::read_definitions(languages, rules, text));
        const auto before = ulsp::edit::read_definitions(languages, rules, text, row_of_aim);
        const auto at = static_cast<std::uint32_t>(text.find(what));
        const std::vector<TextEdit> edits{
            {at, at + static_cast<std::uint32_t>(what.size()), std::move(with)}};
        const auto now = ulsp::edit::apply_edits(text, edits);
        const auto after = ulsp::edit::read_definitions(languages, rules, now);
        std::vector<std::string> out;
        for (const auto& h : ulsp::edit::harm(before, edits, after, Aim{row_of_aim, beside})) {
            out.push_back(std::string(before.facts.str(before.facts.defs.name[h.row])) + ": " +
                          h.change);
        }
        return out;
    }
};

using Harms = std::vector<std::string>;

TEST(EngineDefinitionGuard, AnEditOfItsOwnDefinitionHarmsNone) {
    const Told py{"python", "@cache\ndef a():\n    x = 1\n\n\ndef b():\n    pass\n", "a"};
    EXPECT_EQ(py.harm("@cache\ndef a():\n    x = 1\n", ""), Harms{});
    EXPECT_EQ(py.harm("x = 1", "return 2"), Harms{});
    EXPECT_EQ(py.harm("def a():\n    x = 1\n", "def c():\n    y = 1\n"), Harms{});
}

TEST(EngineDefinitionGuard, ADefinitionThatGoesWithAnotherIsNamed) {
    const Told ts{"typescript", "const a = 1, b = 2;\nfunction c() {}\n", "a"};
    EXPECT_EQ(ts.harm("const a = 1, b = 2;\n", ""), Harms{"b: "});
    EXPECT_EQ(ts.harm("a = 1, ", ""), Harms{});
    EXPECT_EQ(ts.harm("const a = 1", "const a = 3"), Harms{});
}

TEST(EngineDefinitionGuard, WhatStoodBeforeOneIsNotToComeBeforeAnother) {
    const Told py{"python", "@cache\ndef a(): pass\ndef b(): pass\n", "a"};
    EXPECT_EQ(py.harm("def a(): pass\n", ""), Harms{"b: would get `@cache`"});
    const Told rust{"rust", "fn a() {}\n#[cfg(test)]\nfn b() {}\n", "a"};
    EXPECT_EQ(rust.harm("fn a() {}\n#[cfg(test)]\n", ""), Harms{"b: would lose `#[cfg(test)]`"});
}

// A comment that was nobody's doc may turn into one; the doc of another definition may not.
TEST(EngineDefinitionGuard, ADocDoesNotPassToTheNextDefinition) {
    const Told rust{"rust", "/* Notes. */\n/// Of a.\nfn a() {}\nfn b() {}\n", "a"};
    EXPECT_EQ(rust.harm("/// Of a.\nfn a() {}\n", ""), Harms{});
    EXPECT_EQ(rust.harm("fn a() {}\n", ""), Harms{"b: would get `/// Of a.`"});
    EXPECT_EQ(rust.harm("fn b", "// New.\nfn b"), Harms{});
}

TEST(EngineDefinitionGuard, ATextPutBetweenADefinitionAndItsAttributeTakesIt) {
    const Told rust{"rust", "#[cfg(test)]\nfn a() {}\n", "a"};
    EXPECT_EQ(rust.harm("fn ", "fn n() {}\nfn ", true), Harms{"a: would lose `#[cfg(test)]`"});
    EXPECT_EQ(rust.harm("", "#[inline]\n", true), Harms{}) << "that is asked for";
    EXPECT_EQ(rust.harm("", "#[inline]\n"), Harms{});
}

TEST(EngineDefinitionGuard, ADefinitionThatEndsUpInAnotherIsNamed) {
    const Told py{"python", "def a():\n    pass\n\ndef b():\n    pass\n", "a"};
    EXPECT_EQ(py.harm("\nde", "\n    de"), Harms{"b: would be in `a`"});
}

// `@app.get("/a")` is the route, and an attribute of the function that serves it.
TEST(EngineDefinitionGuard, ARouteMayChangeTheAttributeThatSaysIt) {
    const std::string text = "from flask import Flask\napp = Flask(__name__)\n\n"
                             "@app.get('/a')\ndef serve():\n    return 1\n";
    const Told py{"python", text, "GET /a"};
    EXPECT_EQ(py.harm("@app.get('/a')", "@app.get('/b')"), Harms{});
    EXPECT_EQ(py.harm("@app.get('/a')\n", ""), Harms{});
    EXPECT_EQ(py.harm("def serve():\n    return 1\n", ""), Harms{"serve: "});
}

// A rename has no definition of its own to spend: every one has to be there afterwards.
TEST(EngineDefinitionGuard, ARenameKeepsEveryDefinition) {
    const Told py{"python", "LIMIT = 3\ndef a(): return LIMIT\n", ""};
    EXPECT_EQ(py.harm("LIMIT", "limit"), Harms{});
    EXPECT_EQ(py.harm("LIMIT = 3\n", ""), Harms{"LIMIT: "});
    const Told ts{"typescript", "const o = { a, b: 1 };\nfunction c() {}\n", ""};
    EXPECT_EQ(ts.harm("function c", "// function c"), Harms{"c: "});
}

} // namespace
