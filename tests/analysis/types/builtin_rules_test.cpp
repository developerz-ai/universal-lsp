// The built-in type rules come with their language's plugin, loaded when the
// language is first extracted: a row is 22 strings, and a process that answers
// from a warm cache, or indexes one language, must not pay for every language's.
#include "analysis/official_languages.hpp"
#include "analysis/types/rules.hpp"
#include "engine/core/error.hpp"
#include "engine/plugin/official.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

TEST(BuiltinTypeRules, ALanguagesRulesAreTheOnesItsPluginDeclares) {
    const auto* python = types::builtin_type_rules("python");
    ASSERT_NE(python, nullptr);
    EXPECT_EQ(types::builtin_type_rules("python"), python) << "built once, then shared";
    EXPECT_EQ(types::builtin_type_rules("no-such-language"), nullptr);
    EXPECT_EQ(types::builtin_type_rules("json"), nullptr) << "a language without Tier 3";
    std::size_t with_types = 0;
    for (const auto& row : official_rows()) {
        ulsp::plugin::LoadOptions options;
        options.official_grammars.emplace_back(row.id);
        const auto plugin = ulsp::plugin::load_official_plugin(row.dir, options);
        const auto* rules = types::builtin_type_rules(row.id);
        ASSERT_EQ(rules != nullptr, plugin.rules.types.has_value()) << row.id;
        EXPECT_EQ(types::has_builtin_type_rules(row.id), rules != nullptr) << row.id;
        if (rules != nullptr) {
            ++with_types;
            EXPECT_EQ(*rules, types::from_plugin(*plugin.rules.types)) << row.id;
        }
    }
    EXPECT_GE(with_types, 11U)
        << "lua, typescript, tsx, python, go, java, rust, ruby, csharp, kotlin, php";
}

// A row is told by its address: one that only looks like it has no slot.
TEST(OfficialLanguage, ACopyOfARowIsRefused) {
    const std::vector<OfficialRow> copies(official_rows().begin(), official_rows().end());
    for (const OfficialRow& copy : copies) {
        EXPECT_THROW(official_language(copy), ulsp::core::InvariantError) << copy.id;
    }
    for (const OfficialRow& row : official_rows()) {
        EXPECT_EQ(official_language(row).spec.grammar->id, row.id);
    }
}

// In a process of its own (the threadsafe style re-executes this test alone):
// whatever ran before in this one may have asked for rules.
TEST(BuiltinTypeRulesDeathTest, OneLanguagesRulesLoadItsPluginAlone) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            const bool named = types::has_builtin_type_rules("rust") &&
                               !types::has_builtin_type_rules("json") &&
                               types::builtin_type_rules("json") == nullptr;
            const std::size_t after_naming = ulsp::plugin::official_plugin_loads();
            const bool one = types::builtin_type_rules("rust") != nullptr &&
                             types::builtin_type_rules("rust") != nullptr &&
                             ulsp::plugin::official_plugin_loads() == 1;
            std::exit(named && after_naming == 0 && one ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");
}

} // namespace
