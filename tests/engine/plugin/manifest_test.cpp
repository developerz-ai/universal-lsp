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

TEST(EnginePluginManifest, TestsSayWhichFilesTheyAreAndWhatTheyAreGiven) {
    const Plugin p = test::from_source(test::manifest(
        "x", "  entrypoints = { named = { files = { 'examples/*.x' }, marks = { '__main__' } } },\n"
             "  tests = { files = { '*_test.x' },\n"
             "    given = { { files = { 'setup.x' }, to = 'below' },\n"
             "              { functions = { 'TestMain' }, to = 'suite' } } },\n"));
    EXPECT_EQ(p.rules.entrypoints.named_files, (std::vector<std::string>{"examples/*.x"}));
    EXPECT_EQ(p.rules.entrypoints.named_marks, (std::vector<std::string>{"__main__"}));
    EXPECT_EQ(p.rules.tests.files, (std::vector<std::string>{"*_test.x"}));
    ASSERT_EQ(p.rules.tests.given.size(), 2U);
    EXPECT_EQ(p.rules.tests.given[0].to, GivenTo::below);
    EXPECT_EQ(p.rules.tests.given[1].functions, (std::vector<std::string>{"TestMain"}));
    EXPECT_EQ(p.rules.tests.given[1].to, GivenTo::suite);
    const auto files = [](const std::string& body) {
        return test::from_source(test::manifest("x", body)).rules.tests.files;
    };
    EXPECT_FALSE(files("").has_value()) << "the plugin says nothing";
    EXPECT_TRUE(files("  tests = { files = {} },\n")->empty()) << "it says that none is";
}

TEST(EnginePluginManifest, AGivenRuleThatNamesNothingIsRefused) {
    try {
        (void)test::from_source(
            test::manifest("x", "  tests = { given = { { to = 'below' } } },\n"));
        FAIL() << "expected PluginError";
    } catch (const core::PluginError& e) {
        EXPECT_NE(std::string(e.what()).find("tests.given[1]' names neither files nor functions"),
                  std::string::npos)
            << e.what();
    }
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
        "    constructors = { 'init', '@type' },\n"
        "    declarations = 'name_type', implicit_self = true, directory_package = true,\n"
        "    callable_fields = true, globals = { 'JSON', 'Math' }, unseen_names = 'module' },\n"));
    const ReceiverTable& r = p.rules.receivers;
    EXPECT_EQ(r.member_access, 0b10U);   // colon = bit 1
    EXPECT_EQ(r.constructions, 0b1110U); // literal, any_case_literal, new_method = bits 1-3
    EXPECT_EQ(r.constructors, (std::vector<std::string>{"init", "@type"}));
    EXPECT_EQ(r.declarations, 1U);
    EXPECT_TRUE(r.implicit_self);
    EXPECT_TRUE(r.directory_package);
    EXPECT_TRUE(r.callable_fields);
    EXPECT_EQ(r.globals, (std::vector<std::string>{"JSON", "Math"}));
    EXPECT_EQ(unseen_names_names.at(r.unseen_names.value()), "module");

    const ReceiverTable none = test::from_source(test::manifest("x", "")).rules.receivers;
    EXPECT_EQ(none.member_access, 0U);
    EXPECT_EQ(none.constructions, 0U);
    EXPECT_TRUE(none.constructors.empty());
    EXPECT_FALSE(none.declarations.has_value());
    EXPECT_FALSE(none.implicit_self);
    EXPECT_FALSE(none.directory_package);
    EXPECT_FALSE(none.callable_fields);
    EXPECT_TRUE(none.globals.empty());
    EXPECT_FALSE(none.unseen_names.has_value());
}

TEST(EnginePluginManifest, AFamilySaysWhatItsOthersSee) {
    const Plugin p = test::from_source(test::manifest(
        "x", "  receivers = { family = 'jvm', unseen_names = 'package',\n"
             "    elsewhere = { file_class = 'Kt', accessors = true, instances = { 'INSTANCE' },\n"
             "      types = { { name = 'Int', names = { 'int', 'Integer' } } } } },\n"));
    const ReceiverTable& r = p.rules.receivers;
    EXPECT_EQ(r.family, "jvm");
    EXPECT_EQ(r.elsewhere.file_class, "Kt");
    EXPECT_TRUE(r.elsewhere.accessors);
    EXPECT_EQ(r.elsewhere.instances, std::vector<std::string>{"INSTANCE"});
    ASSERT_EQ(r.elsewhere.types.size(), 1U);
    EXPECT_EQ(r.elsewhere.types[0].name, "Int");
    EXPECT_EQ(r.elsewhere.types[0].names, (std::vector<std::string>{"int", "Integer"}));

    const ReceiverTable none = test::from_source(test::manifest("x", "")).rules.receivers;
    EXPECT_TRUE(none.family.empty());
    EXPECT_FALSE(none.elsewhere.file_class.has_value());
}

TEST(EnginePluginManifest, WhatOthersSeeWithoutAFamilyIsRefused) {
    try {
        (void)test::from_source(
            test::manifest("x", "  receivers = { elsewhere = { accessors = true } },\n"));
        FAIL() << "expected PluginError";
    } catch (const core::PluginError& e) {
        EXPECT_NE(std::string(e.what()).find("receivers.elsewhere"), std::string::npos) << e.what();
    }
}

TEST(EnginePluginManifest, AContractHasMembers) {
    const auto contracts = [](const std::string& members) {
        return test::from_source(
                   test::manifest("x", "  receivers = { contracts = { { of = 'Named', "
                                       "members = {" +
                                           members + "} } } },\n"))
            .rules.receivers.contracts;
    };
    const auto one = contracts("'name()', 'Len'");
    ASSERT_EQ(one.size(), 1U);
    EXPECT_EQ(one[0].of, "Named");
    EXPECT_EQ(one[0].members, (std::vector<std::string>{"name()", "Len"}));
    try {
        (void)contracts("");
        FAIL() << "expected PluginError";
    } catch (const core::PluginError& e) {
        EXPECT_NE(std::string(e.what()).find("receivers.contracts[1].members"), std::string::npos)
            << e.what();
    }
}

TEST(EnginePluginManifest, APackageFileIsANameOrTheEndOfOne) {
    const auto reopened = [](const std::string& file) {
        return test::from_source(
                   test::manifest("x", "  reopened = { package_files = { '" + file + "' } },\n"))
            .rules.reopened;
    };
    EXPECT_EQ(reopened("Gemfile").package_files, std::vector<std::string>{"Gemfile"});
    EXPECT_EQ(reopened("*.gemspec").package_files, std::vector<std::string>{"*.gemspec"});
    for (const std::string wrong : {"", "*", "app/Gemfile", "a*.gemspec", "*.gem*"}) {
        EXPECT_THROW((void)reopened(wrong), core::PluginError) << wrong;
    }
    // What holds no definition cannot be opened again.
    EXPECT_THROW(
        (void)test::from_source(test::manifest("x", "  reopened = { kinds = { 'method' } },\n")),
        core::PluginError);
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

TEST(EnginePluginManifest, AutoloadAndAssociationTablesCompile) {
    const Plugin p = test::from_source(test::manifest(
        "x", "  autoload = { suffix = '.rb', application = 'config/application.rb',\n"
             "    parts = { '*.gemspec' }, roots = { 'app/*' }, load_path = { 'lib' } },\n"
             "  associations = { models = { 'Record' }, singular = {\n"
             "    { many = 'news', one = 'news' }, { many = 's', one = '' } } },\n"));
    const AutoloadRules& a = p.rules.autoload;
    EXPECT_EQ(a.suffix, ".rb");
    EXPECT_EQ(a.application, "config/application.rb");
    EXPECT_EQ(a.parts, (std::vector<std::string>{"*.gemspec"}));
    EXPECT_EQ(a.roots, (std::vector<std::string>{"app/*"}));
    EXPECT_EQ(a.load_path, (std::vector<std::string>{"lib"}));
    EXPECT_EQ(p.rules.associations.models, (std::vector<std::string>{"Record"}));
    ASSERT_EQ(p.rules.associations.singular.size(), 2U);
    EXPECT_EQ(p.rules.associations.singular[0].one, "news");
    EXPECT_EQ(p.rules.associations.singular[1].one, "");

    const Rules none = test::from_source(test::manifest("x", "")).rules;
    EXPECT_TRUE(none.autoload.suffix.empty());
    EXPECT_TRUE(none.associations.models.empty());
}

TEST(EnginePluginManifest, AnEndingThatAnEarlierOneAlwaysTakesIsRefused) {
    try {
        (void)test::from_source(test::manifest(
            "x", "  associations = { models = { 'Record' }, singular = {\n"
                 "    { many = 's', one = '' }, { many = 'ies', one = 'y' } } },\n"));
        FAIL() << "expected PluginError";
    } catch (const core::PluginError& e) {
        EXPECT_NE(std::string(e.what()).find("associations.singular[2].many' is \"ies\", which "
                                             "\"s\" before it always takes"),
                  std::string::npos)
            << e.what();
    }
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
    EXPECT_EQ(check("  queries = { facts = '(a (b) @binding (c) @binding.type)' },\n"),
              std::vector<std::string_view>{value_captures_note});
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
