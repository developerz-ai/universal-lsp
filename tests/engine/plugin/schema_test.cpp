// A bad manifest is refused with ONE message naming the file, the key as
// plugin.lua spells it, and the fix. These are goldens: a change to a message
// shows up here, in review.
#include "engine/plugin/schema.hpp"
#include "engine/version.h"
#include "plugin_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <set>

namespace ulsp::plugin {
namespace {

using test::manifest;

std::string load_error(const std::string& lua,
                       std::map<std::string, std::string, std::less<>> files = {}) {
    files.emplace("plugin.lua", lua);
    try {
        (void)test::from_files(std::move(files));
    } catch (const core::PluginError& e) {
        return e.what();
    }
    ADD_FAILURE() << "loaded without error:\n" << lua;
    return {};
}

constexpr std::string_view at = "plugin error at mem/plugin.lua: ";

std::string expect(std::string_view rest) {
    return std::string(at) + std::string(rest);
}

TEST(EnginePluginSchema, MissingRequiredKey) {
    EXPECT_EQ(load_error("return { version = '0.1.0', engine = '>=1.0', languages = { { id = 'x', "
                         "extensions = { '.x' } } }, grammar = { official = 'lua' } }"),
              expect("key 'name' is required but missing (fix: add it — Plugin name: lowercase "
                     "letters, digits, `-` and `_`. Unique among loaded plugins. "
                     "(docs/plugins/schema.md))"));
}

TEST(EnginePluginSchema, WrongTypeNamesTheNestedKey) {
    EXPECT_EQ(load_error("return { name = 'x', version = '0.1.0', engine = '>=1.0', languages = "
                         "{ { id = 'x', extensions = '.x' } }, grammar = { official = 'lua' } }"),
              expect("key 'languages[1].extensions' must be a list, got the string \".x\" (fix: "
                     "write a list, e.g. { \"a\", \"b\" } (docs/plugins/schema.md))"));
}

TEST(EnginePluginSchema, UnknownTopLevelKeyListsTheKnownOnes) {
    EXPECT_EQ(
        load_error(manifest("x", "  langauges = {},\n")),
        expect("key 'langauges' is not a known key (fix: use one of: name, version, engine, "
               "description, languages, grammar, queries, extraction, imports, autoload, "
               "associations, runs, actions, receivers, reopened, entrypoints, tests, completion, "
               "types (docs/plugins/schema.md))"));
}

TEST(EnginePluginSchema, UnknownNestedKey) {
    EXPECT_EQ(load_error(manifest("x", "  queries = { tag = 'queries/tags.scm' },\n")),
              expect("key 'queries.tag' is not a known key (fix: use one of: tags, locals, "
                     "highlights, folds, outline, injections, facts "
                     "(docs/plugins/schema.md))"));
}

TEST(EnginePluginSchema, ValueOutsideChoices) {
    EXPECT_EQ(load_error(manifest("x", "  imports = { resolvers = { { kind = 'root' } } },\n")),
              expect("key 'imports.resolvers[1].kind' is \"root\", not a known value (fix: use one "
                     "of: relative, rooted, module, callback)"));
}

TEST(EnginePluginSchema, FunctionWhereDataBelongs) {
    EXPECT_EQ(load_error(manifest("x", "  description = function() end,\n")),
              expect("key 'description' must be a string, got a function (fix: write a string, "
                     "e.g. \"text\" (docs/plugins/schema.md))"));
}

TEST(EnginePluginSchema, ListWithHoles) {
    EXPECT_EQ(
        load_error(manifest("x", "  completion = { keywords = { [1] = 'a', [3] = 'c' } },\n")),
        expect("key 'completion.keywords' is a list with holes (2 items, highest index 3) "
               "(fix: number list items 1..n without gaps)"));
}

TEST(EnginePluginSchema, TableCycle) {
    EXPECT_EQ(load_error("local t = { 'x' }\nt[2] = t\nreturn { completion = { keywords = t } }"),
              expect("key 'completion.keywords[2]' refers back to a table that contains it (fix: "
                     "build a tree, not a cycle)"));
}

TEST(EnginePluginSchema, MustReturnATable) {
    EXPECT_EQ(load_error("return 42"), expect("plugin.lua must return a table, got number "
                                              "(fix: fix the Lua error in plugin.lua)"));
}

TEST(EnginePluginSchema, LuaSyntaxErrorNamesTheLine) {
    EXPECT_EQ(load_error("return {\n  name = 'x',,\n}"),
              expect("mem/plugin.lua:2: unexpected symbol near ',' (fix: fix the Lua error in "
                     "plugin.lua)"));
}

TEST(EnginePluginSchema, EngineOfAnotherMajorOrALaterMinor) {
    const auto asks = [](const std::string& engine) {
        return load_error("return { name = 'x', version = '0.1.0', engine = '" + engine +
                          "', languages = { { id = 'x', extensions = { '.x' } } }, "
                          "grammar = { official = 'lua' } }");
    };
    const ApiVersion api = plugin_api(ULSP_VERSION_MAJOR, ULSP_VERSION_MINOR);
    const std::string spoken = std::to_string(api.major) + "." + std::to_string(api.minor);
    EXPECT_EQ(asks(">=99.1"),
              expect("key 'engine' asks for >=99.1, and this engine's plugin API is " + spoken +
                     " (fix: upgrade ulsp, or pin an older version of this plugin)"));
    EXPECT_EQ(asks(">=0.7"),
              expect("key 'engine' asks for >=0.7, and this engine's plugin API is " + spoken +
                     ", another major version: keys may have changed meaning or left (fix: use a "
                     "version of the plugin made for " +
                     std::to_string(api.major) +
                     ".x; if it is yours, check it against docs/plugins/schema.md and write "
                     "engine = \">=" +
                     spoken + "\")"));
    // Said of the plugin's version before any key that version had and this one has not.
    const std::string old_key = load_error("return { engine = '>=0.7', scopes = { 'block' } }");
    EXPECT_TRUE(old_key.starts_with(expect("key 'engine' asks for >=0.7"))) << old_key;
    EXPECT_EQ(asks("1.0"), expect("key 'engine' is \"1.0\", not a minimum version (fix: write "
                                  "engine = \">=MAJOR.MINOR\", e.g. \">=1.0\")"));
}

TEST(EnginePluginSchema, ExtensionWithoutDot) {
    EXPECT_EQ(
        load_error("return { name = 'x', version = '0.1.0', engine = '>=1.0', languages = "
                   "{ { id = 'x', extensions = { 'lua' } } }, grammar = { official = 'lua' } }"),
        expect("key 'languages[1].extensions[1]' is \"lua\", not an extension (fix: write it "
               "with the leading dot, e.g. \".lua\")"));
}

TEST(EnginePluginSchema, LanguageMatchingNoFile) {
    EXPECT_EQ(load_error("return { name = 'x', version = '0.1.0', engine = '>=1.0', languages = "
                         "{ { id = 'x' } }, grammar = { official = 'lua' } }"),
              expect("key 'languages[1]' matches no file (fix: give it extensions, filenames or "
                     "shebangs (or several))"));
}

TEST(EnginePluginSchema, UnknownOfficialGrammar) {
    std::string shipped;
    for (const auto& id : test::options().official_grammars) {
        shipped += (shipped.empty() ? "" : ", ") + id;
    }
    EXPECT_EQ(
        load_error("return { name = 'x', version = '0.1.0', engine = '>=1.0', languages = "
                   "{ { id = 'x', extensions = { '.x' } } }, grammar = { official = 'cobol' } }"),
        expect("key 'grammar.official' names \"cobol\", which this engine does not ship "
               "(fix: use one of: " +
               shipped + ")"));
}

TEST(EnginePluginSchema, AGrammarLibraryIsRefusedWithTheReason) {
    const std::string expected =
        "left the schema in 1.0: it described a grammar library of the plugin's own, and this "
        "engine loads none (fix: name a grammar the engine ships: grammar = { official = "
        "\"<id>\" })";
    const auto grammar = [](const std::string& table) {
        return load_error("return { name = 'x', version = '0.1.0', engine = '>=1.0', languages = "
                          "{ { id = 'x', extensions = { '.x' } } }, grammar = " +
                          table + " }");
    };
    EXPECT_EQ(grammar("{ path = 'grammar/x.so' }"), expect("key 'grammar.path' " + expected));
    EXPECT_EQ(grammar("{ path = 'grammar/x.so', symbol = 'tree_sitter_x', abi = { min = 14 } }"),
              expect("key 'grammar.abi' " + expected));
}

// A plugin written for 0.x says these: each refusal names what does the job now.
TEST(EnginePluginSchema, AKeyThatLeftSaysWhatToWriteInstead) {
    EXPECT_EQ(
        load_error(manifest("x", "  test_markers = { calls = { 'it' } },\n")),
        expect("key 'test_markers' left the schema in 1.0: nothing read it (fix: remove it; a "
               "@test or @test.suite capture in `queries.facts` marks a test)"));
    EXPECT_EQ(load_error(manifest("x", "  imports = { calls = { 'use' } },\n")),
              expect("key 'imports.calls' left the schema in 1.0: nothing read it (fix: remove it; "
                     "an @import capture in `queries.facts` extracts an import)"));
    for (const RemovedKey& key : removed_keys()) {
        EXPECT_TRUE(std::ranges::none_of(
            schema(), [&](const FieldSpec& row) { return row.path == key.path; }))
            << key.path << " is a key of the schema and one that left it";
    }
}

TEST(EnginePluginSchema, QueryFileMustExistInsideThePlugin) {
    EXPECT_EQ(load_error(manifest("x", "  queries = { tags = 'queries/tags.scm' },\n")),
              expect("key 'queries.tags' names \"queries/tags.scm\", which does not exist (fix: "
                     "add the file under the plugin dir or fix the path)"));
    EXPECT_EQ(load_error(manifest("x", "  queries = { tags = '../../etc/tags.scm' },\n")),
              expect("key 'queries.tags' is \"../../etc/tags.scm\", outside the plugin dir (fix: "
                     "give a path relative to the plugin dir, without '..')"));
    EXPECT_EQ(load_error(manifest("x", "  queries = { tags = 'tags' },\n")),
              expect("key 'queries.tags' is neither a .scm file path nor query text (fix: name a "
                     "file ending in .scm, or write the query inline, e.g. \"(identifier) @x\")"));
}

TEST(EnginePluginSchema, CallbackResolverNeedsItsFunction) {
    EXPECT_EQ(load_error(manifest("x", "  imports = { resolvers = { { kind = 'callback' } } },\n")),
              expect("key 'imports.resolvers[1].fn' is required when kind = \"callback\" (fix: add "
                     "fn = function(spec, importing_file) ... end)"));
    EXPECT_EQ(
        load_error(manifest("x", "  imports = { resolvers = { { kind = 'relative', fn = "
                                 "function() end } } },\n")),
        expect("key 'imports.resolvers[1].fn' is only read when kind = \"callback\", but kind "
               "is \"relative\" (fix: remove fn, or set kind = \"callback\")"));
}

// One row says what a library type hands on: of two, the first would hold and the other lie.
TEST(EnginePluginSchema, ALibraryTypeHasOneRowAndMakesOneThatHasOne) {
    const auto wrappers = [](std::string_view rows) {
        return load_error(manifest("x", "  types = { style = 'rust', nodes = {}, wrappers = { " +
                                            std::string(rows) + " } },\n"));
    };
    EXPECT_EQ(wrappers("{ types = { 'Option' }, gives = { '?' } }, "
                       "{ types = { 'Result', 'Option' }, gives = { '?' } }"),
              expect("key 'types.wrappers[1].types' names \"Option\", which another row names too "
                     "(fix: give each type one row)"));
    EXPECT_EQ(
        wrappers("{ types = { 'Vec' }, makes = { { type = 'Option', by = { 'first()' } } } }"),
        expect("key 'types.wrappers[1].makes[].type' is \"Option\", which no row of "
               "types.wrappers names (fix: add a row for it, or drop this one)"));
}

// A name spelled as no code spells it is never found: the row would load, and do nothing.
TEST(EnginePluginSchema, ANameThatIsNeverFoundIsRefused) {
    const auto row = [](const std::string& keys) {
        return load_error(manifest("x", "  types = { style = 'rust', nodes = {}, wrappers = { { "
                                        "types = { 'Option' }, " +
                                            keys + " } } },\n"));
    };
    const std::string passes = ", not a method that is given a function (fix: write its name, "
                               "\"map\", or \"map_or:2\" where the function is its second argument "
                               "(2 to 9: the first goes without saying))";
    for (const std::string entry : {"map()", "map:1", "map:0", "map:", "map:12", "Option::map"}) {
        EXPECT_EQ(row("passes = { 'filter', '" + entry + "' }"),
                  expect("key 'types.wrappers[1].passes[2]' is \"" + entry + "\"" + passes));
    }
    EXPECT_EQ(row("wraps = { 'new()' }"),
              expect("key 'types.wrappers[1].wraps[1]' is \"new()\", not a method's name (fix: "
                     "write the name alone, e.g. \"new\")"));
    EXPECT_EQ(load_error(manifest("x", "  types = { style = 'rust', nodes = {}, wrappers = { { "
                                       "types = { 'Rc', 'std::sync::Arc' } } } },\n")),
              expect("key 'types.wrappers[1].types[2]' is \"std::sync::Arc\", and a type is looked "
                     "up by its name alone (fix: write the name without its path or its "
                     "arguments, e.g. \"Arc\")"));
    EXPECT_NO_THROW((void)test::from_files(
        {{"plugin.lua",
          manifest("x", "  types = { style = 'rust', nodes = {}, wrappers = { { types = { "
                        "'Option', '#pair', '[]' }, passes = { 'map', 'map_or:2' }, wraps = { "
                        "'new' } } } },\n")}}));
    EXPECT_EQ(load_error(manifest("x", "  types = { style = 'rust', nodes = { { node = "
                                       "'try_expression', role = 'unwrap' } } },\n")),
              expect("key 'types.nodes[1].type' is missing, and an `unwrap` row says by it how the "
                     "value is taken (fix: name the syntax as types.wrappers[].gives does, e.g. "
                     "type = \"?\")"));
    EXPECT_EQ(load_error(manifest("x", "  extraction = { provider_files = { 'conftest.py', "
                                       "'tests/conftest.py' } },\n")),
              expect("key 'extraction.provider_files[2]' is \"tests/conftest.py\", not the name of "
                     "a file (fix: write the name alone, e.g. \"conftest.py\": one in any "
                     "directory is meant)"));
}

TEST(EnginePluginSchema, AnAutoloadPathIsSpelledAsTheIndexHasIt) {
    const auto with = [](const std::string& roots, const std::string& load_path) {
        return manifest("x",
                        "  autoload = { suffix = '.x', application = 'config/app.x', roots = { '" +
                            roots + "' }, load_path = { 'lib', '" + load_path + "' } },\n");
    };
    const std::string fix = ", not a path below another (fix: write its names with one `/` "
                            "between them, e.g. \"app/*\")";
    for (const std::string path : {"app/", "/app", "./app", "app/**", "app//models", "../app"}) {
        EXPECT_EQ(load_error(with(path, "")),
                  expect("key 'autoload.roots[1]' is \"" + path + "\"" + fix));
    }
    EXPECT_EQ(load_error(with("app/*", "ext/")),
              expect("key 'autoload.load_path[2]' is \"ext/\"" + fix));
    EXPECT_NO_THROW((void)test::from_files({{"plugin.lua", with("app/*/concerns", "")}}));
}

TEST(EnginePluginSchema, ArgumentsAreLuaPositions) {
    EXPECT_EQ(load_error(manifest("x", "  types = { style = 'lua', nodes = {}, metatables = "
                                       "{ { call = 'setmetatable', argument = 0 } } },\n")),
              expect("key 'types.metatables[1].argument' is 0, not an argument position "
                     "(fix: count arguments from 1, as Lua does)"));
}

// One row per node type: the second of two would never be read, or read instead.
TEST(EnginePluginSchema, TypeNodeWithTwoRoles) {
    const auto types = [](const std::string& rows) {
        return manifest("x", "  types = { style = 'python', nodes = {" + rows + "} },\n");
    };
    EXPECT_EQ(load_error(types("{ node = 'assignment', role = 'binding', name = 'left' },"
                               "{ node = 'assignment', role = 'binding', name = 'right' }")),
              expect("key 'types.nodes[2].node' repeats node type \"assignment\" (also "
                     "types.nodes[1]) (fix: give each node type one row (`operator` and `literal` "
                     "rows may share one, and one `annotation` row may sit beside another))"));
    EXPECT_NO_THROW((void)test::from_files(
        {{"plugin.lua", types("{ node = 'integer', role = 'literal', type = 'complex' },"
                              "{ node = 'integer', role = 'literal', type = 'int' },"
                              "{ node = 'integer', role = 'annotation', form = 'literal' }")}}));
}

// `value` is what a branch has where the first of its alternatives is absent:
// with none, the row would ask for the first of nothing.
TEST(EnginePluginSchema, ABranchValueNeedsAlternatives) {
    const auto types = [](const std::string& rows) {
        return manifest("x", "  types = { style = 'php', nodes = {" + rows + "} },\n");
    };
    EXPECT_EQ(load_error(types("{ node = 'conditional_expression', role = 'branch', "
                               "value = 'condition' }")),
              expect("key 'types.nodes[1].value' is a branch's value where the first of its "
                     "`alternatives` is absent, and the row lists none (fix: list the "
                     "alternatives, or drop `value`)"));
    EXPECT_EQ(load_error(types("{ node = 'integer', role = 'literal', type = 'int', "
                               "value = '0x7f' }")),
              expect("key 'types.nodes[1].value' is \"0x7f\", not the greatest number a literal of "
                     "this row holds (fix: spell it in decimal digits, e.g. \"2147483647\")"));
    EXPECT_NO_THROW((void)test::from_files(
        {{"plugin.lua", types("{ node = 'if', role = 'branch' },"
                              "{ node = 'elvis', role = 'branch', value = 'condition', "
                              "alternatives = { 'body' } }")}}));
}

// A bound past 64 bits would hold no literal at all: the row would be skipped
// for every number, `1` included, with nothing to say why.
TEST(EnginePluginSchema, ALiteralBoundFitsSixtyFourBits) {
    const auto types = [](const std::string& rows) {
        return manifest("x", "  types = { style = 'csharp', nodes = {" + rows + "} },\n");
    };
    EXPECT_EQ(load_error(types("{ node = 'integer', role = 'literal', type = 'ulong', "
                               "value = '18446744073709551616' }")),
              expect("key 'types.nodes[1].value' is \"18446744073709551616\", more than 64 bits "
                     "hold (fix: give a bound of at most \"18446744073709551615\")"));
    EXPECT_NO_THROW((void)test::from_files(
        {{"plugin.lua", types("{ node = 'integer', role = 'literal', type = 'ulong', "
                              "value = '18446744073709551615' }")}}));
}

// `a?.b` in C# and Kotlin is null whatever `a` is: it gives the first of
// `nullish`, so a safe-call row needs one.
TEST(EnginePluginSchema, ASafeCallNeedsANullishType) {
    const auto types = [](const std::string& nullish, const std::string& rows) {
        return manifest("x",
                        "  types = { style = 'kotlin', " + nullish + "nodes = {" + rows + "} },\n");
    };
    EXPECT_EQ(load_error(types("", "{ node = 'navigation_expression', role = 'member', "
                                   "object = 'object', property = 'property', optional = true }")),
              expect("key 'types.nodes[1].optional' is true, but types.nullish lists no type for "
                     "a safe call to give (fix: list the language's null in types.nullish, e.g. "
                     "{ \"null\" }, or drop optional)"));
    EXPECT_EQ(load_error(types("", "{ node = 'call_expression', role = 'call', "
                                   "callee = 'function', optional = true }")),
              expect("key 'types.nodes[1].optional' is true, but types.nullish lists no type for "
                     "a safe call to give (fix: list the language's null in types.nullish, e.g. "
                     "{ \"null\" }, or drop optional)"));
    EXPECT_NO_THROW((void)test::from_files(
        {{"plugin.lua", types("nullish = { 'null' }, ",
                              "{ node = 'navigation_expression', role = 'member', "
                              "object = 'object', property = 'property', optional = true }")}}));
}

// A call runs one method, or no edge of it would be right.
TEST(EnginePluginSchema, ARunSaysWhichCallsRunWhat) {
    const auto runs = [](const std::string& rows) {
        return manifest("x", "  runs = {" + rows + "},\n");
    };
    const auto plugin = test::from_files(
        {{"plugin.lua", runs("{ method = 'work', calls = { 'later' }, through = { 'set' } }, "
                             "{ method = 'work', given = { 'later', 'all' }, common = true }")}});
    ASSERT_EQ(plugin.rules.runs.size(), 2U);
    EXPECT_EQ(plugin.rules.runs[0].through, (std::vector<std::string>{"set"}));
    EXPECT_FALSE(plugin.rules.runs[0].common);
    EXPECT_TRUE(plugin.rules.runs[1].common);
    EXPECT_EQ(load_error(runs("{ method = 'work' }")),
              expect("key 'runs[1]' says no call that runs \"work\" (fix: add calls = { "
                     "\"perform_later\" } or given = { \"perform_all_later\" })"));
    EXPECT_EQ(load_error(runs("{ method = 'work', calls = { 'work' } }")),
              expect("key 'runs[1]' has \"work\", which already runs \"work\" (fix: let each "
                     "call run one method, of another name)"));
    EXPECT_EQ(load_error(runs("{ method = 'a', calls = { 'later' } }, "
                              "{ method = 'b', given = { 'later' } }")),
              expect("key 'runs[2]' has \"later\", which already runs \"a\" (fix: let each call "
                     "run one method, of another name)"));
}

TEST(EnginePluginSchema, NoPluginLua) {
    try {
        (void)test::from_files({});
        FAIL() << "expected PluginError";
    } catch (const core::PluginError& e) {
        EXPECT_STREQ(e.what(), "plugin error at mem: there is no plugin.lua in this plugin dir "
                               "(fix: a plugin dir holds plugin.lua at its root "
                               "(docs/plugins/authoring.md))");
    }
}

// The table itself: every row's parent exists and is a table; every list says
// what its items are; no path twice.
TEST(EnginePluginSchema, TableIsWellFormed) {
    std::set<std::string_view> seen;
    for (const FieldSpec& row : schema()) {
        EXPECT_TRUE(seen.insert(row.path).second) << "duplicate row " << row.path;
        if (row.type == FieldType::list) {
            const std::string item = std::string(row.path) + "[]";
            EXPECT_TRUE(std::any_of(schema().begin(), schema().end(),
                                    [&](const FieldSpec& r) { return r.path == item; }))
                << row.path << " has no [] row";
        }
        const auto cut = row.path.find_last_of(".[");
        if (cut == std::string_view::npos) {
            continue;
        }
        const std::string_view parent = row.path.substr(0, cut);
        const auto p = std::find_if(schema().begin(), schema().end(),
                                    [&](const FieldSpec& r) { return r.path == parent; });
        ASSERT_NE(p, schema().end()) << row.path << " has no parent row " << parent;
        EXPECT_TRUE(p->type == FieldType::list || p->type == FieldType::record) << row.path;
        EXPECT_FALSE(row.summary.empty()) << row.path;
    }
    for (const ProvisionalKey& key : provisional_keys()) {
        EXPECT_TRUE(seen.contains(key.path)) << key.path << " is provisional and no key";
    }
}

TEST(EnginePluginSchema, WhatIsUnderAProvisionalKeyIsProvisional) {
    for (const std::string_view path :
         {"types", "types.nodes[].role", "receivers.declarations", "queries.folds"}) {
        EXPECT_NE(provisional(path), nullptr) << path;
    }
    for (const std::string_view path : {"queries", "queries.tags", "imports.resolvers[].kind",
                                        "entrypoints", "typesetting", "languages[].id"}) {
        EXPECT_EQ(provisional(path), nullptr) << path;
    }
}

} // namespace
} // namespace ulsp::plugin
