// Installed plugins as languages of a workspace's registry
// (parse/plugin_languages.hpp, ADR 0018 amendment): an id of their own beside
// their grammar's and in their extractor version, their own type rules, their
// Lua callbacks run when an import is resolved — and every official language's
// cache key exactly what it was before ids and grammars came apart.
#include "../engine/plugin/plugin_fixture.hpp"
#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/graph/code_graph.hpp"
#include "analysis/official_languages.hpp"
#include "analysis/parse/plugin_languages.hpp"
#include "engine/core/hash.hpp"
#include "engine/plugin/official.hpp"
#include "engine/version.h"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace ulsp::analysis {
namespace {

namespace fs = std::filesystem;
using parse::LanguageRegistry;

const fs::path toy_dir = fs::path(ULSP_PLUGIN_FIXTURES) / "toy-lang";
const fs::path starlark_dir = fs::path(ULSP_PLUGIN_EXAMPLES) / "starlark";

const LanguageRegistry& official() {
    return LanguageRegistry::builtin();
}

std::shared_ptr<const LanguageRegistry> installing(std::vector<plugin::Plugin> plugins,
                                                   plugin::Budget budget = {}) {
    return parse::with_plugins(official(), std::move(plugins), budget);
}

// What an official language's version hashed before language ids existed apart from
// grammar ids, spelled out byte by byte. Not derived from the code under test: a
// change here re-extracts every cache of every user.
std::uint64_t version_before_ids(const Grammar& grammar, const parse::QuerySources& queries,
                                 std::string_view rules) {
    std::string acc;
    extract::append_framed(acc, ULSP_VERSION_STRING);
    extract::append_framed(acc, parse::kExtractorRevision);
    extract::append_framed(acc, grammar.id);
    extract::append_framed(acc, std::to_string(ts_language_abi_version(grammar.language)));
    if (const auto* meta = ts_language_metadata(grammar.language)) {
        extract::append_framed(acc, std::to_string(meta->major_version) + "." +
                                        std::to_string(meta->minor_version) + "." +
                                        std::to_string(meta->patch_version));
    }
    extract::append_framed(acc, queries.tags);
    extract::append_framed(acc, queries.facts);
    extract::append_framed(acc, queries.locals);
    extract::append_framed(acc, queries.injections);
    acc += rules;
    return core::hash64(acc);
}

TEST(PluginLanguages, OfficialCacheKeysDoNotMove) {
    const auto loads = plugin::official_plugin_loads(); // the process's: another test may have some
    ASSERT_FALSE(official_rows().empty());
    for (const OfficialRow& row : official_rows()) {
        const parse::Language* language = official().find(row.id);
        ASSERT_NE(language, nullptr) << row.id;
        EXPECT_EQ(language->extractor_version(),
                  version_before_ids(language->grammar(), language->sources(), row.rules))
            << row.id;
    }
    EXPECT_EQ(plugin::official_plugin_loads(), loads) << "versioning ran plugin Lua";
}

TEST(PluginLanguages, AnInstalledLanguageHasAnIdOfItsOwn) {
    const auto languages =
        installing({plugin::load_plugin_dir(starlark_dir, ulsp::test::options())});
    const parse::Language* starlark = languages->find("starlark");
    ASSERT_NE(starlark, nullptr);
    EXPECT_EQ(starlark->id(), "starlark");
    EXPECT_EQ(starlark->grammar().id, "python");
    EXPECT_NE(starlark->extractor_version(), official().find("python")->extractor_version());
    EXPECT_EQ(languages->detect("pkg/BUILD.bazel", ""), starlark);
    EXPECT_EQ(languages->detect("tools/gen.py", ""), official().find("python"));
    EXPECT_EQ(languages->find("python"), official().find("python"))
        << "the official languages are shared, their compiled queries with them";
    EXPECT_EQ(official().find("starlark"), nullptr) << "installing changes no other registry";
    EXPECT_EQ(test::extract("starlark", "def f():\n    pass\n", *languages).language, "starlark");
}

// A new version's resolvers, callbacks or claims shape no facts, but its files must
// be detected and resolved again: its plugin.lua is part of the version.
TEST(PluginLanguages, ANewVersionOfAnInstalledPluginIsANewExtractorVersion) {
    plugin::Plugin v1 = plugin::load_plugin_dir(toy_dir, ulsp::test::options());
    plugin::Plugin v2 = v1;
    v2.source += "\n-- 2.0.0: another resolver\n";
    EXPECT_NE(installing({std::move(v1)})->find("toy")->extractor_version(),
              installing({std::move(v2)})->find("toy")->extractor_version());
}

TEST(PluginLanguages, ALanguageClaimingAnOfficialExtensionIsRefused) {
    plugin::Plugin starlark = plugin::load_plugin_dir(starlark_dir, ulsp::test::options());
    starlark.manifest.languages.at(0).extensions.emplace_back(".py");
    EXPECT_THROW((void)installing({std::move(starlark)}), core::ConfigError);
}

// Tier 3 for an installed language: its plugin's `types` table, indexed against
// its grammar, never the official language's of the same grammar.
TEST(PluginLanguages, TypeRulesAreTheLanguagesOwn) {
    plugin::Plugin moon = plugin::load_official_plugin("lua", ulsp::test::options());
    plugin::LanguageSpec& spec = moon.manifest.languages.at(0);
    spec = {.id = "moon",
            .extensions = {".moon"},
            .shared_extensions = {},
            .content_markers = {},
            .filenames = {},
            .shebangs = {},
            .aliases = {}};
    moon.manifest.name = "moon";
    const auto languages = installing({std::move(moon)});
    const parse::Language* language = languages->find("moon");
    ASSERT_NE(language, nullptr);
    EXPECT_TRUE(language->has_type_rules());
    ASSERT_NE(language->type_rules(), nullptr);
    EXPECT_NE(language->type_rules(), official().find("lua")->type_rules());
    EXPECT_FALSE(installing({plugin::load_plugin_dir(starlark_dir, ulsp::test::options())})
                     ->find("starlark")
                     ->has_type_rules());
}

std::string edges_of(const std::shared_ptr<const LanguageRegistry>& languages,
                     const std::map<std::string, std::string>& files,
                     graph::CodeGraph* keep = nullptr) {
    graph::CodeGraph local(*languages);
    graph::CodeGraph& g = keep != nullptr ? *keep : local;
    for (const auto& [path, text] : files) {
        const parse::Language* language = languages->detect(path, text);
        if (language == nullptr) {
            ADD_FAILURE() << "no language for " << path;
            continue;
        }
        g.upsert(path, resolve::in_memory(std::make_shared<const extract::FileFacts>(
                           test::extract(language->id(), text, *languages))));
    }
    g.settle();
    std::string out;
    for (const auto& line : g.dump_edges()) {
        out += line.find(" -contains[") == std::string::npos ? line + '\n' : "";
    }
    return out;
}

const std::map<std::string, std::string> greeting{
    {"main.toy", "use(\"@greet\")\nfunction main() hello() end\n"},
    {"vendor/greet.toy", "function hello() end\n"},
};

// toy-lang's second resolver is a Lua function: `@greet` -> vendor/greet.toy.
TEST(PluginLanguages, AnImportResolvesThroughThePluginsCallback) {
    const auto languages = installing({plugin::load_plugin_dir(toy_dir, ulsp::test::options())});
    const std::string edges = edges_of(languages, greeting);
    EXPECT_NE(edges.find("main.toy -imports[resolved]-> vendor/greet.toy"), std::string::npos)
        << edges;
    EXPECT_NE(edges.find("main.toy:main -calls[resolved]-> vendor/greet.toy:hello"),
              std::string::npos)
        << edges;
}

// The callback named vendor/greet.toy before it existed: its arrival re-resolves.
TEST(PluginLanguages, AFileArrivingWhereACallbackPointedReResolvesTheImport) {
    const auto languages = installing({plugin::load_plugin_dir(toy_dir, ulsp::test::options())});
    graph::CodeGraph g(*languages);
    EXPECT_EQ(edges_of(languages, {{"main.toy", greeting.at("main.toy")}}, &g).find("imports"),
              std::string::npos);
    const std::string edges =
        edges_of(languages, {{"vendor/greet.toy", greeting.at("vendor/greet.toy")}}, &g);
    EXPECT_NE(edges.find("main.toy -imports[resolved]-> vendor/greet.toy"), std::string::npos)
        << edges;
}

// A callback that overruns its budget answers "unknown": no edge, and no throw.
TEST(PluginLanguages, ACallbackOverrunningItsBudgetResolvesNothing) {
    const plugin::Plugin spin = ulsp::test::from_files(
        {{"plugin.lua", "return {\n"
                        "  name = \"spin\", version = \"0.1.0\", engine = \">=1.0\",\n"
                        "  languages = { { id = \"spin\", extensions = { \".spin\" } } },\n"
                        "  grammar = { official = \"lua\" },\n"
                        "  queries = { facts = \"queries/facts.scm\" },\n"
                        "  imports = { resolvers = { { kind = \"callback\",\n"
                        "    fn = function(spec, from) while true do end end } } },\n"
                        "}\n"},
         {"queries/facts.scm", test::read_file((toy_dir / "queries/facts.scm").string())}});
    const auto languages = installing({spin}, {.instructions = 10'000});
    const std::string edges =
        edges_of(languages, {{"a.spin", "use(\"b.spin\")\n"}, {"b.spin", "function f() end\n"}});
    EXPECT_EQ(edges.find("imports"), std::string::npos) << edges;
}

} // namespace
} // namespace ulsp::analysis
