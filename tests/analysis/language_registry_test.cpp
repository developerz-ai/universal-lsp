// Language detection and per-language query compilation.
#include "analysis/parse/language_registry.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;
using parse::LanguageRegistry;

std::string_view detected(std::string_view path, std::string_view head = {},
                          const parse::DetectOverrides& overrides = {}) {
    const auto* lang = LanguageRegistry::builtin().detect(path, head, overrides);
    return lang == nullptr ? "<none>" : lang->id();
}

TEST(LanguageRegistry, EveryBuiltinLanguageCompilesItsQueries) {
    for (const auto& lang : LanguageRegistry::builtin().languages()) {
        SCOPED_TRACE(std::string(lang->id()));
        EXPECT_NO_THROW({
            (void)lang->tags();
            (void)lang->facts();
            (void)lang->locals();
            (void)lang->injections();
        });
    }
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
        (void)registry.find("python")->facts();
        FAIL() << "expected ConfigError";
    } catch (const ulsp::core::ConfigError& e) {
        EXPECT_NE(std::string(e.what()).find("python facts query"), std::string::npos) << e.what();
    }
}

TEST(LanguageRegistry, UnknownDefinitionKindIsAConfigError) {
    const auto registry =
        python_with_facts("(function_definition name: (identifier) @name) @definition.gizmo");
    EXPECT_THROW((void)registry.find("python")->facts(), ulsp::core::ConfigError);
}

TEST(LanguageRegistry, UnknownLiteralKindIsAConfigError) {
    const auto registry = python_with_facts("(string) @literal.url");
    EXPECT_THROW((void)registry.find("python")->facts(), ulsp::core::ConfigError);
    const auto ok = python_with_facts("(string) @literal.env_var");
    EXPECT_NO_THROW((void)ok.find("python")->facts());
}

TEST(LanguageRegistry, ExtractorVersionChangesWithRules) {
    const auto registry = python_with_facts("(identifier) @name @reference.read");
    EXPECT_NE(registry.find("python")->extractor_version(),
              test::language("python").extractor_version());
}

} // namespace
