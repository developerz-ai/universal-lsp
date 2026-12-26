// Loading: a community plugin from a path, the official Lua plugin compiled
// in, and the native structs both compile to.
#include "../core/temp_dir.hpp"
#include "engine/plugin/official.hpp"
#include "plugin_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>

namespace ulsp::plugin {
namespace {

const std::filesystem::path toy_dir = std::filesystem::path(ULSP_PLUGIN_FIXTURES) / "toy-lang";

TEST(EnginePluginManifest, CommunityPluginLoadsFromAPath) {
    const Plugin p = load_plugin_dir(toy_dir, test::options());
    EXPECT_EQ(p.origin, toy_dir.generic_string());
    EXPECT_EQ(p.manifest.name, "toy-lang");
    EXPECT_EQ(p.manifest.version, "1.2.3");
    EXPECT_EQ(p.manifest.description, "toy language for the plugin system tests");
    EXPECT_EQ(p.manifest.engine.major, 1U);
    EXPECT_EQ(p.manifest.engine.minor, 0U);
    ASSERT_EQ(p.manifest.languages.size(), 1U);
    const LanguageSpec& toy = p.manifest.languages[0];
    EXPECT_EQ(toy.id, "toy");
    EXPECT_EQ(toy.extensions, (std::vector<std::string>{".toy", ".toy.txt"}));
    EXPECT_EQ(toy.filenames, (std::vector<std::string>{"Toyfile"}));
    EXPECT_EQ(toy.shebangs, (std::vector<std::string>{"toy"}));
    EXPECT_EQ(p.manifest.grammar, "lua");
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
    EXPECT_EQ(lua->manifest.grammar, "lua");
    for (const QueryKind kind : {QueryKind::tags, QueryKind::locals, QueryKind::highlights,
                                 QueryKind::folds, QueryKind::outline, QueryKind::injections}) {
        EXPECT_FALSE(lua->manifest.query(kind).empty())
            << query_kind_names[static_cast<std::size_t>(kind)];
    }
    EXPECT_TRUE(lua->callbacks.empty()); // Lua's rules are all declarative
}

TEST(EnginePluginManifest, LuaRulesCompileToNativeStructs) {
    const auto official = load_official_plugins(test::options());
    const auto lua = std::find_if(official.begin(), official.end(),
                                  [](const Plugin& p) { return p.manifest.name == "lua"; });
    ASSERT_NE(lua, official.end());
    const Rules& rules = lua->rules;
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

    EXPECT_EQ(rules.entrypoints.files, (std::vector<std::string>{"main.lua", "bin/*.lua"}));
    EXPECT_EQ(rules.completion.keywords.size(), 22U);
    EXPECT_EQ(rules.completion.snippets.front().label, "function");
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

TEST(EnginePluginManifest, FixtureRulesCompileForInstalledPlugins) {
    EXPECT_TRUE(test::from_source(test::manifest("x")).rules.fixtures.empty());
    const auto p = test::from_source(test::manifest("x", R"(
  fixtures = {
    { files = { 'setup.x', '**/setup.x' }, scope = 'directory' },
    { files = { '**/support/**' }, scope = 'suite', suites = { 'checks', 'specs' } },
  },
)"));
    ASSERT_EQ(p.rules.fixtures.size(), 2U);
    EXPECT_EQ(p.rules.fixtures[0].files, (std::vector<std::string>{"setup.x", "**/setup.x"}));
    EXPECT_EQ(p.rules.fixtures[0].scope, FixtureScope::directory);
    EXPECT_TRUE(p.rules.fixtures[0].suites.empty());
    EXPECT_EQ(p.rules.fixtures[1].scope, FixtureScope::suite);
    EXPECT_EQ(p.rules.fixtures[1].suites, (std::vector<std::string>{"checks", "specs"}));
}

TEST(EnginePluginManifest, FixtureRulesRefuseUnusableScopes) {
    for (const auto& [row, key] : std::vector<std::pair<std::string, std::string>>{
             {"files = {}, scope = 'directory'", "files"},
             {"files = { '' }, scope = 'directory'", "files[1]"},
             {"files = { '!**/conftest.py' }, scope = 'directory'", "files[1]"},
             {"files = { '#comment' }, scope = 'directory'", "files[1]"},
             {"files = { '   ' }, scope = 'directory'", "files[1]"},
             {"files = { 'x', '!' }, scope = 'directory'", "files[2]"},
             {"files = { '/' }, scope = 'directory'", "files[1]"},
             {"files = { 'x' }, scope = 'directory', suites = {}", "suites"},
             {"files = { 'x' }, scope = 'suite'", "suites"},
             {"files = { 'x' }, scope = 'suite', suites = {}", "suites"},
             {"files = { 'x' }, scope = 'suite', suites = { '' }", "suites[1]"},
             {"files = { 'x' }, scope = 'suite', suites = { '..' }", "suites[1]"},
             {"files = { 'x' }, scope = 'suite', suites = { 'a/b' }", "suites[1]"},
             {"files = { 'x' }, scope = 'suite', suites = { 's*' }", "suites[1]"}}) {
        try {
            (void)test::from_source(test::manifest("x", "fixtures = { { " + row + " } },"));
            ADD_FAILURE() << row;
        } catch (const core::PluginError& e) {
            EXPECT_NE(std::string(e.what()).find("fixtures[1]." + key), std::string::npos);
            EXPECT_NE(std::string(e.what()).find("fix:"), std::string::npos);
        }
    }
}

TEST(EnginePluginManifest, OfficialFixtureConventionsAreDeclared) {
    const auto python = load_official_plugin("python", test::options());
    ASSERT_EQ(python.rules.fixtures.size(), 1U);
    EXPECT_EQ(python.rules.fixtures[0].files,
              (std::vector<std::string>{"conftest.py", "**/conftest.py"}));
    EXPECT_EQ(python.rules.fixtures[0].scope, FixtureScope::directory);
    const auto ruby = load_official_plugin("ruby", test::options());
    ASSERT_EQ(ruby.rules.fixtures.size(), 1U);
    EXPECT_EQ(ruby.rules.fixtures[0].scope, FixtureScope::suite);
    EXPECT_EQ(ruby.rules.fixtures[0].suites, (std::vector<std::string>{"test", "spec"}));
    EXPECT_EQ(ruby.rules.fixtures[0].files,
              (std::vector<std::string>{"**/factories.rb", "**/factories/**", "**/support/**",
                                        "**/spec_helper.rb"}));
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
        "x", "  receivers = { member_access = { 'colon' },\n"
             "    constructions = { 'literal', 'any_case_literal', 'new_method' },\n"
             "    constructors = { 'init', '@type' },\n"
             "    declarations = 'name_type', implicit_self = true, directory_package = true,\n"
             "    unseen_names = 'module' },\n"));
    const ReceiverTable& r = p.rules.receivers;
    EXPECT_EQ(r.member_access, 0b10U);   // colon = bit 1
    EXPECT_EQ(r.constructions, 0b1110U); // literal, any_case_literal, new_method = bits 1-3
    EXPECT_EQ(r.constructors, (std::vector<std::string>{"init", "@type"}));
    EXPECT_EQ(r.declarations, 1U);
    EXPECT_TRUE(r.implicit_self);
    EXPECT_TRUE(r.directory_package);
    EXPECT_EQ(unseen_names_names.at(r.unseen_names.value()), "module");

    const ReceiverTable none = test::from_source(test::manifest("x", "")).rules.receivers;
    EXPECT_EQ(none.member_access, 0U);
    EXPECT_EQ(none.constructions, 0U);
    EXPECT_TRUE(none.constructors.empty());
    EXPECT_FALSE(none.declarations.has_value());
    EXPECT_FALSE(none.implicit_self);
    EXPECT_FALSE(none.directory_package);
    EXPECT_FALSE(none.unseen_names.has_value());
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

TEST(EnginePluginManifest, SharedExtensionsComeWithTheirMarkers) {
    const auto load = [](const std::string& fields) {
        return test::from_source("return { name = \"x\", version = \"0.1.0\", engine = \">=1.0\",\n"
                                 "languages = { { id = \"x\", extensions = { \".x\" }, " +
                                 fields + " } },\ngrammar = { official = \"lua\" } }\n");
    };
    const Plugin p = load(R"(shared_extensions = { ".h" }, content_markers = { "class * {" })");
    EXPECT_EQ(p.manifest.languages[0].shared_extensions, (std::vector<std::string>{".h"}));
    EXPECT_EQ(p.manifest.languages[0].content_markers, (std::vector<std::string>{"class * {"}));

    const std::string shared = R"(shared_extensions = { ".h" })";
    const std::vector<std::pair<std::string, std::string>> refused{
        {shared, "'languages[1].shared_extensions' is given without content_markers"},
        {R"(content_markers = { "a b" })",
         "'languages[1].content_markers' is given without shared_extensions"},
        {shared + R"(, content_markers = { "a b", "" })",
         R"('languages[1].content_markers[2]' "" is empty)"},
        {shared + R"(, content_markers = { "*" })",
         R"('languages[1].content_markers[1]' "*" does not start with a word)"},
        {shared + R"(, content_markers = { "class" })",
         R"('languages[1].content_markers[1]' "class" is a single token)"},
        {shared + R"(, content_markers = { "class * ..." })",
         R"('languages[1].content_markers[1]' "class * ..." ends in `...`)"},
        {shared + R"(, content_markers = { "class X{" })",
         R"('languages[1].content_markers[1]' "class X{" is not tokens)"},
        {R"(shared_extensions = { "h" }, content_markers = { "a b" })",
         R"('languages[1].shared_extensions[1]' is "h", not an extension)"},
        {R"(shared_extensions = { ".x" }, content_markers = { "a b" })",
         R"('languages[1].shared_extensions[1]' is ".x", listed in extensions too)"}};
    for (const auto& [fields, problem] : refused) {
        try {
            (void)load(fields);
            ADD_FAILURE() << "loaded: " << fields;
        } catch (const core::PluginError& e) {
            EXPECT_NE(std::string(e.what()).find("mem/plugin.lua"), std::string::npos) << e.what();
            EXPECT_NE(std::string(e.what()).find(problem), std::string::npos) << e.what();
        }
    }
}

// The rule, on engines this build is not: `>=M.N` is that minor or a later one of
// major M. A plugin written for 1.x never runs on a 2.x that changed a key's meaning.
TEST(EnginePluginManifest, AMinimumEngineMeansItsMajorVersion) {
    struct Row {
        ApiVersion asked;
        ApiVersion engine;
        std::string_view fix; // "": loads
    };

    for (const auto& [asked, engine, fix] :
         {Row{{1, 0}, {1, 0}, ""}, Row{{1, 0}, {1, 9}, ""}, Row{{1, 4}, {1, 4}, ""},
          Row{{1, 4}, {1, 3}, "upgrade ulsp"}, Row{{2, 0}, {1, 9}, "upgrade ulsp"},
          Row{{1, 0}, {2, 0}, "write engine = \">=2.0\""},
          Row{{0, 7}, {1, 0}, "write engine = \">=1.0\""}}) {
        const auto refused = engine_refusal(asked, engine);
        const std::string at = std::to_string(asked.major) + "." + std::to_string(asked.minor) +
                               " on " + std::to_string(engine.major) + "." +
                               std::to_string(engine.minor);
        ASSERT_EQ(refused.has_value(), !fix.empty()) << at;
        if (refused) {
            EXPECT_NE(refused->fix.find(fix), std::string::npos) << at << ": " << refused->fix;
        }
    }
}

// The release commit changes version.h and nothing else: what loads on the 0.x
// tree must load on the 1.0.0 it becomes, and what 1.0.0 refuses it refuses already.
TEST(EnginePluginManifest, TheTreeBeforeOneSpeaksItsApiAlready) {
    EXPECT_EQ(plugin_api(0, 7).major, 1U);
    EXPECT_EQ(plugin_api(0, 7).minor, 0U);
    EXPECT_EQ(plugin_api(1, 3).major, 1U);
    EXPECT_EQ(plugin_api(1, 3).minor, 3U);
}

TEST(EnginePluginManifest, PluginCheckNamesWhatIsProvisional) {
    const auto check = [](const std::string& extra) {
        const test::TempDir dir;
        std::ofstream(dir.path() / "plugin.lua") << test::manifest("x", extra);
        return check_plugin_dir(dir.path(), test::options()).provisional;
    };
    EXPECT_TRUE(check("").empty());
    EXPECT_TRUE(check("  queries = { facts = '(call) @reference.call ; @route.path' },\n").empty())
        << "a comment captures nothing";
    EXPECT_EQ(check("  queries = { facts = '(call) @definition.route', folds = '(x) @fold' },\n"
                    "  receivers = { implicit_self = true },\n"
                    "  types = { style = 'lua', nodes = {} },\n"),
              (std::vector<std::string_view>{"queries.folds", "receivers", "types",
                                             route_captures_note}));
}

TEST(EnginePluginManifest, PluginCheckReportsWhatLoaded) {
    const CheckReport toy = check_plugin_dir(toy_dir, test::options());
    EXPECT_EQ(toy.name, "toy-lang");
    EXPECT_EQ(toy.version, "1.2.3");
    EXPECT_EQ(toy.description, "toy language for the plugin system tests");
    EXPECT_EQ(toy.languages, (std::vector<std::string>{"toy"}));
    EXPECT_EQ(toy.queries, (std::vector<std::string_view>{"tags", "highlights", "facts"}));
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
