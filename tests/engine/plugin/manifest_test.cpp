// Loading: a community plugin from a path, the official Lua plugin compiled
// in, and the native structs both compile to.
#include "plugin_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace ulsp::plugin {
namespace {

const std::filesystem::path toy_dir = std::filesystem::path(ULSP_PLUGIN_FIXTURES) / "toy-lang";

TEST(EnginePluginManifest, CommunityPluginLoadsFromAPath) {
    const Plugin p = load_plugin_dir(toy_dir, test::options());
    EXPECT_EQ(p.origin, toy_dir.generic_string());
    EXPECT_EQ(p.manifest.name, "toy-lang");
    EXPECT_EQ(p.manifest.version, "1.2.3");
    EXPECT_EQ(p.manifest.description, "toy language for the plugin system tests");
    EXPECT_EQ(p.manifest.engine_major, 0U);
    EXPECT_EQ(p.manifest.engine_minor, 0U);
    ASSERT_EQ(p.manifest.languages.size(), 1U);
    const LanguageSpec& toy = p.manifest.languages[0];
    EXPECT_EQ(toy.id, "toy");
    EXPECT_EQ(toy.extensions, (std::vector<std::string>{".toy", ".toy.txt"}));
    EXPECT_EQ(toy.filenames, (std::vector<std::string>{"Toyfile"}));
    EXPECT_EQ(toy.shebangs, (std::vector<std::string>{"toy"}));
    EXPECT_EQ(std::get<OfficialGrammar>(p.manifest.grammar).id, "lua");
    EXPECT_NE(p.manifest.query(QueryKind::tags).find("@definition.function"), std::string::npos);
    EXPECT_EQ(p.manifest.query(QueryKind::highlights), "(identifier) @variable"); // inline
    EXPECT_TRUE(p.manifest.query(QueryKind::locals).empty());
}

TEST(EnginePluginManifest, CallbacksAreRecordedByPath) {
    const Plugin p = load_plugin_dir(toy_dir, test::options());
    ASSERT_EQ(p.callbacks.size(), 1U);
    EXPECT_EQ(p.callbacks[0].display, "imports.resolvers[2].fn");
    ASSERT_EQ(p.rules.imports.resolvers.size(), 2U);
    EXPECT_EQ(p.rules.imports.resolvers[0].kind, ResolverKind::relative);
    EXPECT_FALSE(p.rules.imports.resolvers[0].callback.has_value());
    EXPECT_EQ(p.rules.imports.resolvers[1].kind, ResolverKind::callback);
    ASSERT_TRUE(p.rules.imports.resolvers[1].callback.has_value());
    EXPECT_EQ(p.rules.imports.resolvers[1].callback.value().slot, 0U);
}

TEST(EnginePluginManifest, OfficialLuaPluginIsCompiledIn) {
    const auto official = load_official_plugins(test::options());
    const auto lua = std::find_if(official.begin(), official.end(),
                                  [](const Plugin& p) { return p.manifest.name == "lua"; });
    ASSERT_NE(lua, official.end());
    EXPECT_EQ(lua->origin, "plugins/lua");
    EXPECT_EQ(std::get<OfficialGrammar>(lua->manifest.grammar).id, "lua");
    for (const QueryKind kind : {QueryKind::tags, QueryKind::locals, QueryKind::highlights,
                                 QueryKind::folds, QueryKind::outline, QueryKind::injections}) {
        EXPECT_FALSE(lua->manifest.query(kind).empty())
            << query_kind_names[static_cast<std::size_t>(kind)];
    }
    EXPECT_TRUE(lua->manifest.query(QueryKind::textobjects).empty());
    EXPECT_TRUE(lua->callbacks.empty()); // Lua's rules are all declarative
}

TEST(EnginePluginManifest, LuaRulesCompileToNativeStructs) {
    const auto official = load_official_plugins(test::options());
    const auto lua = std::find_if(official.begin(), official.end(),
                                  [](const Plugin& p) { return p.manifest.name == "lua"; });
    ASSERT_NE(lua, official.end());
    const Rules& rules = lua->rules;
    EXPECT_EQ(rules.scopes.scope_nodes.front(), "chunk");
    ASSERT_EQ(rules.scopes.definitions.size(), 2U);
    EXPECT_EQ(rules.scopes.definitions[0].node, "function_declaration");
    EXPECT_EQ(rules.scopes.definitions[0].name_field, "name"); // the default
    EXPECT_EQ(rules.scopes.definitions[0].kind, DefinitionKind::function);
    EXPECT_EQ(rules.scopes.reference_nodes, (std::vector<std::string>{"identifier"}));

    EXPECT_EQ(rules.imports.calls, (std::vector<std::string>{"require"}));
    EXPECT_FALSE(rules.imports.wildcard);
    ASSERT_EQ(rules.imports.resolvers.size(), 2U);
    const ImportResolver& module = rules.imports.resolvers[0];
    EXPECT_EQ(module.kind, ResolverKind::module);
    EXPECT_EQ(module.separator, ".");
    EXPECT_EQ(module.roots, (std::vector<std::string>{"", "lua/", "src/"}));
    EXPECT_EQ(module.suffixes, (std::vector<std::string>{".lua", "/init.lua"}));
    EXPECT_EQ(rules.imports.resolvers[1].kind, ResolverKind::relative);
    EXPECT_EQ(rules.imports.resolvers[1].separator, ".");

    EXPECT_EQ(rules.extraction.qualifier, "."); // the default
    ASSERT_EQ(rules.extraction.keywords.size(), 1U);
    EXPECT_EQ(rules.extraction.keywords[0].token, "local");
    EXPECT_EQ(rules.extraction.keywords[0].visibility, 2U); // visibility_names[2] == "private"
    EXPECT_EQ(rules.extraction.keywords[0].modifiers, 0U);

    EXPECT_EQ(rules.test_markers.calls, (std::vector<std::string>{"describe", "it", "test"}));
    EXPECT_EQ(rules.entrypoints.files, (std::vector<std::string>{"main.lua", "bin/*.lua"}));
    ASSERT_EQ(rules.frameworks.size(), 1U);
    ASSERT_EQ(rules.frameworks[0].routes.size(), 3U);
    EXPECT_EQ(rules.frameworks[0].routes[0].method, "GET");
    EXPECT_EQ(rules.frameworks[0].routes[2].method, "ANY"); // the default
    EXPECT_EQ(rules.frameworks[0].routes[2].path_argument, 1U);
    EXPECT_EQ(rules.frameworks[0].routes[2].handler_argument, 2U);
    EXPECT_EQ(rules.completion.keywords.size(), 22U);
    EXPECT_EQ(rules.completion.snippets.front().label, "function");
    ASSERT_EQ(rules.string_literals.size(), 1U);
    EXPECT_EQ(rules.string_literals[0].kind, LiteralKind::env_var);
    EXPECT_EQ(rules.string_literals[0].argument, 1U);
}

TEST(EnginePluginManifest, ExtractionTableCompilesToIndexesAndBits) {
    const Plugin p = test::from_source(test::manifest(
        "x", "  extraction = { qualifier = '::', wrappers = { 'export_statement' },\n"
             "    name_visibility = 'underscore_is_private',\n"
             "    keywords = { { token = 'pub', visibility = 'public' },\n"
             "                 { token = 'async', modifiers = { 'async', 'static' } } } },\n"
             "  imports = { wildcard = true },\n"));
    const ExtractionTable& e = p.rules.extraction;
    EXPECT_EQ(e.qualifier, "::");
    EXPECT_EQ(e.wrappers, (std::vector<std::string>{"export_statement"}));
    EXPECT_EQ(e.name_visibility, 1U);
    ASSERT_EQ(e.keywords.size(), 2U);
    EXPECT_EQ(e.keywords[0].visibility, 0U);
    EXPECT_FALSE(e.keywords[1].visibility.has_value());
    EXPECT_EQ(e.keywords[1].modifiers, 0b11U); // static = bit 0, async = bit 1
    EXPECT_TRUE(p.rules.imports.wildcard);
}

TEST(EnginePluginManifest, AKeywordThatSetsNothingIsRefused) {
    try {
        (void)test::from_source(
            test::manifest("x", "  extraction = { keywords = { { token = 'pub' } } },\n"));
        FAIL() << "expected PluginError";
    } catch (const core::PluginError& e) {
        EXPECT_NE(std::string(e.what()).find("extraction.keywords[1]' sets neither"),
                  std::string::npos)
            << e.what();
    }
}

TEST(EnginePluginManifest, ReceiverTableCompilesToBitsAndIndexes) {
    const Plugin p = test::from_source(test::manifest(
        "x",
        "  receivers = { member_access = { 'colon' },\n"
        "    constructions = { 'literal', 'any_case_literal', 'new_method' },\n"
        "    declarations = 'name_type', implicit_self = true, directory_package = true },\n"));
    const ReceiverTable& r = p.rules.receivers;
    EXPECT_EQ(r.member_access, 0b10U);   // colon = bit 1
    EXPECT_EQ(r.constructions, 0b1110U); // literal, any_case_literal, new_method = bits 1-3
    EXPECT_EQ(r.declarations, 1U);
    EXPECT_TRUE(r.implicit_self);
    EXPECT_TRUE(r.directory_package);

    const ReceiverTable none = test::from_source(test::manifest("x", "")).rules.receivers;
    EXPECT_EQ(none.member_access, 0U);
    EXPECT_EQ(none.constructions, 0U);
    EXPECT_FALSE(none.declarations.has_value());
    EXPECT_FALSE(none.implicit_self);
    EXPECT_FALSE(none.directory_package);
}

TEST(EnginePluginManifest, AnyCaseLiteralWithoutLiteralIsRefused) {
    try {
        (void)test::from_source(
            test::manifest("x", "  receivers = { constructions = { 'any_case_literal' } },\n"));
        FAIL() << "expected PluginError";
    } catch (const core::PluginError& e) {
        EXPECT_NE(std::string(e.what()).find("receivers.constructions' has \"any_case_literal\""),
                  std::string::npos)
            << e.what();
    }
}

TEST(EnginePluginManifest, AnUnknownReceiverSpellingIsRefused) {
    EXPECT_THROW((void)test::from_source(
                     test::manifest("x", "  receivers = { member_access = { 'dot' } },\n")),
                 core::PluginError);
}

TEST(EnginePluginManifest, RootedResolverDefaultsToTheWorkspaceRoot) {
    const Plugin p = test::from_source(
        test::manifest("x", "  imports = { resolvers = { { kind = 'rooted' } } },\n"));
    EXPECT_EQ(p.rules.imports.resolvers.at(0).roots, (std::vector<std::string>{""}));
}

TEST(EnginePluginManifest, PluginCheckReportsWhatLoaded) {
    const CheckReport toy = check_plugin_dir(toy_dir, test::options());
    EXPECT_EQ(toy.name, "toy-lang");
    EXPECT_EQ(toy.version, "1.2.3");
    EXPECT_EQ(toy.languages, (std::vector<std::string>{"toy"}));
    EXPECT_EQ(toy.queries, (std::vector<std::string_view>{"tags", "highlights"}));
    EXPECT_EQ(toy.callbacks, 1U);

    const CheckReport lua = check_plugin_dir(
        std::filesystem::path(ULSP_SOURCE_DIR) / "plugins" / "lua", test::options());
    EXPECT_EQ(lua.name, "lua");
    EXPECT_EQ(lua.queries.size(), 7U);
}

TEST(EnginePluginManifest, PluginCheckRefusesWhatALoadRefuses) {
    EXPECT_THROW((void)check_plugin_dir(toy_dir / "queries", test::options()), core::PluginError);
}

// A worker thread re-runs plugin.lua and must find each function where the
// load found it; a table that changes between runs is refused, loudly.
TEST(EnginePluginManifest, CallbackMissingOnReRunIsRefused) {
    LuaState state;
    const std::string first = test::with_callback("x", "return 1");
    const Chunk chunk = state.load(first, "mem/plugin.lua");
    try {
        (void)state.pin(test::manifest("x"), "mem/plugin.lua", chunk.callbacks);
        FAIL() << "expected PluginError";
    } catch (const core::PluginError& e) {
        EXPECT_STREQ(e.what(),
                     "plugin error at mem/plugin.lua: imports.resolvers[1].fn is not a function "
                     "when plugin.lua runs again; plugin.lua must build the same table on every "
                     "run (fix: make plugin.lua deterministic: same table every run)");
    }
}

} // namespace
} // namespace ulsp::plugin
