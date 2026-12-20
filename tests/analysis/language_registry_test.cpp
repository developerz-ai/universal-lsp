// Language detection and per-language query compilation.
#include "analysis/parse/language_registry.hpp"
#include "analysis/types/rules.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using parse::LanguageRegistry;

std::string_view detected(std::string_view path, std::string_view head = {},
                          const parse::DetectOverrides& overrides = {}) {
    const auto* lang = LanguageRegistry::builtin().detect(path, head, overrides);
    return lang == nullptr ? "<none>" : lang->id();
}

/// Every builtin language id: one test per language, so ctest compiles their
/// queries on every core instead of all of them on one.
std::vector<std::string> builtin_ids() {
    std::vector<std::string> ids;
    for (const auto& lang : LanguageRegistry::builtin().languages()) {
        ids.emplace_back(lang->id());
    }
    return ids;
}

class BuiltinQueries : public ::testing::TestWithParam<std::string> {};

TEST_P(BuiltinQueries, CompileForTheLanguage) {
    const auto* lang = LanguageRegistry::builtin().find(GetParam());
    ASSERT_NE(lang, nullptr) << GetParam();
    EXPECT_NO_THROW({
        const auto q = lang->queries();
        (void)q.extraction();
        (void)q.locals();
        (void)q.injections();
        (void)(q.has_routes() ? &q.routes() : nullptr); // compiled when a file first needs it
    });
}

std::string test_name(std::string name) {
    std::ranges::replace_if(
        name, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) == 0; }, '_');
    return name;
}

INSTANTIATE_TEST_SUITE_P(EveryBuiltinLanguage, BuiltinQueries, ::testing::ValuesIn(builtin_ids()),
                         [](const auto& param_info) { return test_name(param_info.param); });

struct Loads {
    std::size_t registry = 0;
    std::size_t rules = 0;
};

// Before any test ran: the suite above starts the registry. A process that parses
// Python pays for one load, and its type rules come from the same one.
const Loads loads_at_start = [] {
    Loads loads;
    const auto* python = LanguageRegistry::builtin().find("python");
    loads.registry = ulsp::plugin::official_plugin_loads();
    if (python->spec().origin == "plugins/python" &&
        types::builtin_type_rules("python") != nullptr) {
        loads.rules = ulsp::plugin::official_plugin_loads();
    }
    return loads;
}();

TEST(OfficialPlugins, TheRegistryLoadsNone) {
    EXPECT_EQ(loads_at_start.registry, 0U);
}

TEST(OfficialPlugins, ALanguageAndItsTypeRulesShareOneLoad) {
    EXPECT_EQ(loads_at_start.rules, 1U);
}

TEST(LanguageRegistry, EveryBuiltinLanguageGetsAQueryTest) {
    EXPECT_GE(builtin_ids().size(), 50U) << "the parameterised suite above would run nothing";
}

// A daemon at rest drops every compiled query (they pinned ~8-17 MiB of heap
// after a polyglot index); a handle taken before the drop stays valid, and
// the next use compiles them again.
TEST(LanguageRegistry, DroppedQueriesRecompileAndHeldOnesStayValid) {
    const LanguageRegistry registry({LanguageRegistry::builtin().find("python")->spec()});
    const auto* python = registry.find("python");
    ASSERT_NE(python, nullptr);
    EXPECT_FALSE(python->queries_compiled());
    const auto held = python->queries();
    EXPECT_TRUE(python->queries_compiled());
    registry.drop_queries();
    EXPECT_FALSE(python->queries_compiled());
    const auto facts = test::extract("python", "def f():\n    return 1\n", registry);
    EXPECT_EQ(facts.defs.size(), 1U);
    EXPECT_GT(held.extraction().capture_count(), 0U); // the held handle still owns its queries
    EXPECT_TRUE(python->queries_compiled());
}

TEST(LanguageRegistry, DetectsByExtensionAndFileName) {
    EXPECT_EQ(detected("src/a.ts"), "typescript");
    EXPECT_EQ(detected("src/A.TSX"), "tsx");
    EXPECT_EQ(detected("x/y.py"), "python");
    EXPECT_EQ(detected("Rakefile"), "ruby");
    EXPECT_EQ(detected("lib.rs"), "rust");
    EXPECT_EQ(detected("notes.txt"), "<none>");
}

TEST(LanguageRegistry, FallsBackToShebangThenModeline) {
    EXPECT_EQ(detected("bin/tool", "#!/usr/bin/env python3\nprint(1)\n"), "python");
    EXPECT_EQ(detected("bin/tool", "#!/usr/bin/env -S node --flag\n"), "javascript");
    EXPECT_EQ(detected("bin/tool", "#!/bin/bash\n"), "bash");
    EXPECT_EQ(detected("bin/tool", "#!/usr/bin/python3.12\n"), "python");
    EXPECT_EQ(detected("conf", "# vim: set ft=ruby:\n"), "ruby");
    EXPECT_EQ(detected("conf", "-- -*- mode: lua -*-\n"), "lua");
    EXPECT_EQ(detected("conf", "nothing here\n"), "<none>");
}

TEST(LanguageRegistry, ConfigOverrideWinsAndMustNameARegisteredLanguage) {
    EXPECT_EQ(detected("a.h"), "c");
    EXPECT_EQ(detected("a.h", {}, {{".h", "cpp"}}), "cpp");
    EXPECT_EQ(detected("BUILD", {}, {{"BUILD", "python"}}), "python");
    EXPECT_THROW((void)detected("a.h", {}, {{".h", "cobol"}}), ulsp::core::ConfigError);
}

TEST(LanguageRegistry, FindsByAliasCaseInsensitively) {
    const auto& r = LanguageRegistry::builtin();
    EXPECT_EQ(r.find_by_name("py"), r.find("python"));
    EXPECT_EQ(r.find_by_name("TypeScript"), r.find("typescript"));
    EXPECT_EQ(r.find_by_name("c++"), r.find("cpp"));
    EXPECT_EQ(r.find_by_name("klingon"), nullptr);
}

TEST(LanguageRegistry, RejectsAnExtensionClaimedTwice) {
    auto a = test::language("python").spec();
    auto b = test::language("ruby").spec();
    b.extensions.push_back(".py");
    std::vector<parse::LanguageSpec> specs;
    specs.push_back(std::move(a));
    specs.push_back(std::move(b));
    EXPECT_THROW(LanguageRegistry{std::move(specs)}, ulsp::core::ConfigError);
}

parse::LanguageRegistry python_with_facts(std::string facts) {
    auto spec = test::language("python").spec();
    spec.rules.facts_query = std::move(facts);
    std::vector<parse::LanguageSpec> specs;
    specs.push_back(std::move(spec));
    return parse::LanguageRegistry(std::move(specs));
}

TEST(LanguageRegistry, BrokenRuleQueryIsAConfigErrorNamingTheLanguage) {
    const auto registry = python_with_facts("(function_definition name: (nonexistent_node) @name)");
    try {
        (void)registry.find("python")->queries();
        FAIL() << "expected ConfigError";
    } catch (const ulsp::core::ConfigError& e) {
        EXPECT_NE(std::string(e.what()).find("python facts query"), std::string::npos) << e.what();
    }
}

TEST(LanguageRegistry, UnknownDefinitionKindIsAConfigError) {
    const auto registry =
        python_with_facts("(function_definition name: (identifier) @name) @definition.gizmo");
    EXPECT_THROW((void)registry.find("python")->queries(), ulsp::core::ConfigError);
}

TEST(LanguageRegistry, UnknownLiteralKindIsAConfigError) {
    const auto registry = python_with_facts("(string) @literal.url");
    EXPECT_THROW((void)registry.find("python")->queries(), ulsp::core::ConfigError);
    const auto ok = python_with_facts("(string) @literal.env_var");
    EXPECT_NO_THROW((void)ok.find("python")->queries());
}

// A community language can use an official grammar under a different id. Its id,
// detection and cache key all follow the plugin, not the grammar; an official
// language's version bytes must not move when it declares its own (equal) id.
TEST(LanguageRegistry, APluginIdDistinctFromItsGrammarIdIsItsIdentity) {
    const auto& builtin = LanguageRegistry::builtin();
    const auto* python = builtin.find("python");
    ASSERT_NE(python, nullptr);

    auto spec = python->spec();
    spec.id = "starlark";
    spec.extensions = {".star"};
    spec.file_names.clear();
    spec.interpreters.clear();
    spec.aliases.clear();
    const LanguageRegistry registry({std::move(spec)});

    const auto* starlark = registry.find("starlark");
    ASSERT_NE(starlark, nullptr);
    EXPECT_EQ(starlark->id(), "starlark");
    EXPECT_EQ(starlark->completion().keywords.size(), python->completion().keywords.size());
    EXPECT_EQ(starlark->grammar().id, "python");
    EXPECT_EQ(registry.find("python"), nullptr);
    EXPECT_EQ(registry.find_by_name("starlark"), starlark);
    EXPECT_EQ(registry.detect("tools/BUILD.star", ""), starlark);
    EXPECT_NE(starlark->extractor_version(), python->extractor_version());

    // Official ids are still their grammar's: the pinned bytes cannot move.
    auto official = python->spec();
    official.id = std::string(python->grammar().id);
    const LanguageRegistry official_registry({std::move(official)});
    EXPECT_EQ(official_registry.find("python")->extractor_version(), python->extractor_version());
}

TEST(LanguageRegistry, ExtractorVersionChangesWithRules) {
    const auto registry = python_with_facts("(identifier) @name @reference.read");
    EXPECT_NE(registry.find("python")->extractor_version(),
              test::language("python").extractor_version());
}

// Receiver rules change which receivers and bindings a file's facts hold.
TEST(LanguageRegistry, ExtractorVersionChangesWithReceiverRules) {
    const auto base = test::language("python").extractor_version();
    auto spec = test::language("python").spec();
    spec.rules.receivers.arrow = true;
    std::vector<parse::LanguageSpec> specs;
    specs.push_back(std::move(spec));
    const parse::LanguageRegistry registry(std::move(specs));
    EXPECT_NE(registry.find("python")->extractor_version(), base);
}

} // namespace
