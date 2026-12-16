// A third-party plugin kept outside plugins/ and docs/plugins/examples/ must
// work through the same public seams: load/check from a directory, load beside
// the official plugins, and turn its own queries and tables into FileFacts.
// third_party/example_plugin is the worked example (docs/plugins/authoring.md).
#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/grammars.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/plugin/registry.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#ifndef ULSP_THIRD_PARTY_PLUGIN
#error "ULSP_THIRD_PARTY_PLUGIN must name the example plugin fixture directory"
#endif

namespace ulsp {
namespace {

namespace fs = std::filesystem;
namespace extract = analysis::extract;

const fs::path example_dir = fs::path(ULSP_THIRD_PARTY_PLUGIN);

plugin::LoadOptions shipped() {
    plugin::LoadOptions options;
    for (const analysis::Grammar& g : analysis::grammars()) {
        options.official_grammars.emplace_back(g.id);
    }
    return options;
}

plugin::Plugin load_example() {
    return plugin::load_plugin_dir(example_dir, shipped());
}

// The daemon's own load path for an installed plugin: everything, including a
// fresh Lua state and every query, is validated before it serves a request.
TEST(ThirdPartyPlugins, ExamplePluginPassesTheCheck) {
    const plugin::CheckReport report = plugin::check_plugin_dir(example_dir, shipped());
    EXPECT_EQ(report.name, "example_plugin");
    EXPECT_EQ(report.version, "0.1.0");
    EXPECT_EQ(report.languages, std::vector<std::string>{"example"});
    EXPECT_EQ(report.queries,
              (std::vector<std::string_view>{"tags", "highlights", "outline", "facts"}));
    EXPECT_EQ(report.callbacks, 0U);
}

TEST(ThirdPartyPlugins, ExamplePluginLoadsBesideEveryOfficialPlugin) {
    auto plugins = plugin::load_official_plugins(shipped());
    plugins.push_back(load_example());
    const plugin::Registry registry(std::move(plugins));
    for (const std::string_view path :
         {"main.example", "src/model.example", "Examplefile", "bin/tool.example"}) {
        const auto match = registry.for_path(path);
        ASSERT_TRUE(match.has_value()) << path;
        EXPECT_EQ(match->language->id, "example") << path;
    }
    EXPECT_EQ(registry.for_path("tools/gen.py")->language->id, "python");
    EXPECT_EQ(registry.for_shebang("#!/usr/bin/env example")->language->id, "example");
}

// Every inline query compiles against the grammar the plugin declares. The
// compiler rejects unknown node types and unsupported predicates at this seam.
TEST(ThirdPartyPlugins, ExamplePluginQueriesCompileAgainstTheDeclaredGrammar) {
    const plugin::Plugin p = load_example();
    const auto& declared = std::get<plugin::OfficialGrammar>(p.manifest.grammar);
    const analysis::Grammar* grammar = analysis::find_grammar(declared.id);
    ASSERT_NE(grammar, nullptr) << declared.id;
    for (std::size_t k = 0; k < plugin::query_kind_names.size(); ++k) {
        const auto kind = static_cast<plugin::QueryKind>(k);
        const std::string_view text = p.manifest.query(kind);
        if (text.empty())
            continue;
        EXPECT_NO_THROW({
            const analysis::parse::CompiledQuery query(
                grammar->language, text, p.origin + " " + std::string(plugin::query_kind_names[k]));
            EXPECT_NE(query.get(), nullptr);
        }) << plugin::query_kind_names[k];
    }
}

constexpr std::string_view kSample = R"(local load = require("model")

function build(value)
  local result = load(value)
  return result
end

function test_build()
  build(1)
end
)";

analysis::parse::Language example_language(const plugin::Plugin& p) {
    const auto& grammar = std::get<plugin::OfficialGrammar>(p.manifest.grammar);
    const plugin::LanguageSpec& spec = p.manifest.languages.at(0);
    return analysis::parse::Language({
        .grammar = analysis::find_grammar(grammar.id),
        .rules = extract::rules_from_plugin(p),
        .highlights = extract::QueryText(p.manifest.query(plugin::QueryKind::highlights)),
        .origin = p.origin,
        .extensions = spec.extensions,
        .shared_extensions = spec.shared_extensions,
        .content_markers = spec.content_markers,
        .file_names = spec.filenames,
        .interpreters = spec.shebangs,
        .aliases = spec.aliases,
        .imports = p.rules.imports,
        .entrypoints = p.rules.entrypoints,
    });
}

TEST(ThirdPartyPlugins, ExamplePluginExtractsDefinitionsImportsAndTests) {
    const plugin::Plugin p = load_example();
    const analysis::parse::Language language = example_language(p);
    ASSERT_NE(language.highlights(), nullptr) << "highlights compile against the Lua grammar";

    ASSERT_NO_THROW({
        const extract::FileFacts f = extract::extract_file_facts(language, kSample, {}).value();
        EXPECT_FALSE(f.syntax_errors);

        std::vector<std::string> defs;
        for (std::size_t i = 0; i < f.defs.size(); ++i) {
            defs.emplace_back(extract::to_string(f.defs.kind[i]));
        }
        EXPECT_NE(std::find(defs.begin(), defs.end(), "function"), defs.end());

        ASSERT_EQ(f.imports.size(), 1U);
        EXPECT_EQ(f.str(f.imports.spec[0]), "model");

        ASSERT_EQ(f.tests.size(), 1U);
        EXPECT_EQ(f.str(f.tests.name[0]), "test_build");
    });
}

} // namespace
} // namespace ulsp
