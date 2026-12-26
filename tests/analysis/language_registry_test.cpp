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

// Which scope a name is in costs a tenth of what an extraction compiles, and what other
// language a text is less; an answer that extracts nothing pays for what it asks alone, and an
// extraction afterwards for the rest.
TEST(LanguageRegistry, ScopesAreCompiledWithoutTheExtraction) {
    const LanguageRegistry registry({LanguageRegistry::builtin().find("typescript")->spec()});
    const auto* typescript = registry.find("typescript");
    ASSERT_NE(typescript, nullptr);
    const auto injections = typescript->injections_query();
    ASSERT_NE(injections, nullptr);
    const auto scope = typescript->scope_query();
    ASSERT_NE(scope, nullptr);
    EXPECT_FALSE(typescript->queries_compiled());
    EXPECT_EQ(typescript->queries().scope_query(), scope.get()) << "compiled twice";
    EXPECT_EQ(typescript->queries().injections(), injections.get()) << "compiled twice";
    registry.drop_queries();
    EXPECT_NE(typescript->scope_query(), scope);
    EXPECT_NE(typescript->injections_query(), injections);
}

// Told by a query that does not compile: who asks for the other one never sees it.
TEST(LanguageRegistry, WhatOtherLanguageATextIsCompilesNoScopes) {
    auto broken = LanguageRegistry::builtin().find("typescript")->spec();
    broken.rules.locals_query = "(no_such_node) @local.scope";
    const LanguageRegistry registry({broken});
    const auto* typescript = registry.find("typescript");
    ASSERT_NE(typescript, nullptr);
    EXPECT_NE(typescript->injections_query(), nullptr);
    EXPECT_THROW((void)typescript->scope_query(), ulsp::core::ConfigError);
    EXPECT_THROW((void)typescript->queries(), ulsp::core::ConfigError) << "as a plugin is loaded";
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
    try {
        (void)registry.find("python")->queries();
        FAIL() << "expected ConfigError";
    } catch (const ulsp::core::ConfigError& e) {
        const std::string what = e.what();
        EXPECT_NE(what.find("unknown kind @definition.gizmo"), std::string::npos) << what;
        EXPECT_NE(what.find("module, class, struct, interface, enum"), std::string::npos) << what;
    }
}

TEST(LanguageRegistry, UnknownLiteralKindIsAConfigError) {
    const auto registry = python_with_facts("(string) @literal.url");
    EXPECT_THROW((void)registry.find("python")->queries(), ulsp::core::ConfigError);
    const auto ok = python_with_facts("(string) @literal.env_var");
    EXPECT_NO_THROW((void)ok.find("python")->queries());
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

// The JavaScript grammar loses half the functions of a file with types: 70 of 131 in React's
// largest.
TEST(LanguageRegistry, JavaScriptWithTheTypesOfFlowIsReadAsTsx) {
    for (const std::string text :
         {"import type {Fiber} from './types';\n", "import type Fiber from './types';\n",
          "import typeof Fiber from './types';\n", "export type {Fiber};\n",
          "export type Lanes = number;\n", "type Work = {lanes: number};\n",
          "function run(root: Root) {}\n", "function run(): void {}\n",
          "async function run(root, lanes: Lanes) {}\nfunction all(a, b = c()): A {}\n"}) {
        EXPECT_EQ(detected("src/a.js", text), "tsx") << text;
        EXPECT_EQ(detected("src/a.mjs", text), "tsx") << text;
    }
    for (const std::string text :
         {"import type from './types';\n", "import type, {Fiber} from './types';\n",
          "const type = {lanes: 1};\ntype = {};\n", "export const type = 1;\n",
          "// function run(root: Root) {}\nconst a = 'import type {A}';\n",
          "const run = on ? function (a) { return a; } : null;\n",
          "switch (a) { case run(b): break; }\nconst o = {run(a, b) {}, c: run()};\n"}) {
        EXPECT_EQ(detected("src/a.js", text), "javascript") << text;
    }
    EXPECT_EQ(detected("src/a.cjs", "type Work = {};\n"), "javascript") << "a build's output";
}

// A test or a program stays one when somebody gives it types: what plugins/javascript says of the
// files that both may read, plugins/tsx says too.
TEST(LanguageRegistry, AFileWithTheTypesOfFlowIsATestWhereOneWithoutIs) {
    const auto& script = test::language("javascript").spec();
    const auto& typed = test::language("tsx").spec();
    const auto lacks = [&](const std::vector<std::string>& of, const std::vector<std::string>& in) {
        std::string out;
        for (const auto& pattern : of) {
            const bool shared = std::ranges::any_of(
                typed.shared_extensions, [&](const auto& e) { return pattern.ends_with(e); });
            out += shared && std::ranges::find(in, pattern) == in.end() ? pattern + " " : "";
        }
        return out;
    };
    ASSERT_TRUE(script.tests.files && typed.tests.files);
    EXPECT_EQ(lacks(*script.tests.files, *typed.tests.files), "");
    ASSERT_EQ(script.tests.given.size(), 1U);
    ASSERT_EQ(typed.tests.given.size(), 1U);
    EXPECT_EQ(lacks(script.tests.given[0].files, typed.tests.given[0].files), "");
    EXPECT_EQ(lacks(script.entrypoints.files, typed.entrypoints.files), "");
    EXPECT_EQ(lacks(script.entrypoints.named_files, typed.entrypoints.named_files), "");
}

} // namespace
