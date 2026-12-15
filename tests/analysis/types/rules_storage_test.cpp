// The built-in type rules are held as saved bytes and become a TypeRules when
// a language's first file asks: a row is 22 strings, and a process that only
// answers from a warm cache (or indexes one language) paid for every row of
// every language.
#include "analysis/official_plugins.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/types/rules.hpp"
#include "engine/core/error.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>

namespace {

using namespace ulsp::analysis;

TEST(TypeRulesStorage, EveryOfficialPluginsRulesSurviveSaving) {
    std::size_t with_types = 0;
    const auto plugins = official_plugins();
    for (const auto& plugin : *plugins) {
        if (!plugin.rules.types) {
            continue;
        }
        ++with_types;
        const types::TypeRules rules = types::from_plugin(*plugin.rules.types);
        const std::string saved = types::save(rules);
        EXPECT_EQ(types::restore(saved), rules) << plugin.origin;
        EXPECT_EQ(types::fingerprint(types::restore(saved)), types::fingerprint(rules));
        // A row is ~700 bytes as a NodeRule; saved, a few dozen.
        EXPECT_LE(saved.size(), rules.nodes.size() * 96 + 1024) << plugin.origin;
    }
    EXPECT_GE(with_types, 7U) << "lua, typescript, tsx, python, go, java, rust";
}

TEST(TypeRulesStorage, EveryFieldIsSavedInItsOwnPlace) {
    types::TypeRules rules;
    rules.style = types::Style::python;
    types::NodeRule n;
    n.node = "node";
    n.role = types::Role::declares;
    n.form = types::AnnotationForm::literal;
    n.type = "type";
    n.name = "name";
    n.annotation = "annotation";
    n.value = "value";
    n.names = "names";
    n.values = "values";
    n.local_under = "local_under";
    n.parameters = "parameters";
    n.result = "result";
    n.body = "body";
    n.type_parameters = "type_parameters";
    n.object = "object";
    n.property = "property";
    n.callee = "callee";
    n.arguments = "arguments";
    n.field = "field";
    n.key = "key";
    n.shorthand = "shorthand";
    n.extends = "extends";
    n.modifier = "modifier";
    n.operators = {"+", "", "-"};
    for (const unsigned bits : {1U, 2U, 4U}) {
        n.assign = (bits & 1U) != 0;
        n.optional = (bits & 2U) != 0;
        n.method = (bits & 4U) != 0;
        rules.nodes.push_back(n);
    }
    rules.nodes.emplace_back();
    rules.metatables = {{.call = "setmetatable", .argument = 2}, {.call = "", .argument = 7}};
    rules.nullish = {"nil", "undefined"};
    rules.opaque = {"any"};
    rules.array_type = "Array";
    rules.promise_type = "Promise";
    rules.primitives = {"int", "str"};
    rules.optional_type = "Optional";
    rules.union_type = "Union";
    rules.object_members = {"toString"};
    for (const bool closed : {false, true}) {
        rules.closed_classes = closed;
        rules.strict_arity = !closed;
        EXPECT_EQ(types::restore(types::save(rules)), rules);
    }
    EXPECT_EQ(types::restore(types::save({})), types::TypeRules{});
}

TEST(TypeRulesStorage, MalformedBytesAreRefused) {
    types::TypeRules rules;
    rules.nodes.emplace_back().node = "identifier";
    const std::string saved = types::save(rules);
    EXPECT_THROW(types::restore(saved.substr(0, saved.size() - 1)), ulsp::core::InvariantError);
    EXPECT_THROW(types::restore(saved + "x"), ulsp::core::InvariantError);
    std::string bad_style = saved;
    bad_style[0] = 9;
    EXPECT_THROW(types::restore(bad_style), ulsp::core::InvariantError);
}

TEST(TypeRulesStorage, ALanguagesRulesAreTheOnesItsPluginDeclares) {
    const auto* python = types::builtin_type_rules("python");
    ASSERT_NE(python, nullptr);
    EXPECT_EQ(types::builtin_type_rules("python"), python) << "built once, then shared";
    EXPECT_EQ(types::builtin_type_rules("no-such-language"), nullptr);
    EXPECT_EQ(types::builtin_type_rules("json"), nullptr) << "a language without Tier 3";
    const auto plugins = official_plugins();
    for (const auto& plugin : *plugins) {
        if (!plugin.rules.types) {
            continue;
        }
        for (const auto& language : plugin.manifest.languages) {
            const auto* rules = types::builtin_type_rules(language.id);
            ASSERT_NE(rules, nullptr) << language.id;
            EXPECT_EQ(*rules, types::from_plugin(*plugin.rules.types)) << language.id;
            EXPECT_EQ(types::builtin_type_fingerprint(language.id), types::fingerprint(*rules));
        }
    }
    EXPECT_EQ(types::builtin_type_fingerprint("json"), "");
}

// In a process of its own (the threadsafe style re-executes this test alone):
// whatever ran before in this one may have asked for rules.
TEST(TypeRulesStorageDeathTest, TheRegistryBuildsNoLanguagesRules) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            const auto& registry = parse::LanguageRegistry::builtin();
            const bool versioned = registry.find("python") != nullptr &&
                                   registry.find("python")->extractor_version() != 0;
            const std::size_t after_registry = types::builtin_type_rules_built();
            const bool one = types::builtin_type_rules("rust") != nullptr &&
                             types::builtin_type_rules("rust") != nullptr &&
                             types::builtin_type_rules_built() == 1;
            std::exit(versioned && after_registry == 0 && one ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");
}

} // namespace
