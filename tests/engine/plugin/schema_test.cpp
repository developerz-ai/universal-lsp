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
    EXPECT_EQ(load_error("return { version = '0.1.0', engine = '>=0.0', languages = { { id = 'x', "
                         "extensions = { '.x' } } }, grammar = { official = 'lua' } }"),
              expect("key 'name' is required but missing (fix: add it — Plugin name: lowercase "
                     "letters, digits, `-` and `_`. Unique among loaded plugins. "
                     "(docs/plugins/schema.md))"));
}

TEST(EnginePluginSchema, WrongTypeNamesTheNestedKey) {
    EXPECT_EQ(load_error("return { name = 'x', version = '0.1.0', engine = '>=0.0', languages = "
                         "{ { id = 'x', extensions = '.x' } }, grammar = { official = 'lua' } }"),
              expect("key 'languages[1].extensions' must be a list, got the string \".x\" (fix: "
                     "write a list, e.g. { \"a\", \"b\" } (docs/plugins/schema.md))"));
}

TEST(EnginePluginSchema, UnknownTopLevelKeyListsTheKnownOnes) {
    EXPECT_EQ(
        load_error(manifest("x", "  langauges = {},\n")),
        expect(
            "key 'langauges' is not a known key (fix: use one of: name, version, engine, "
            "description, languages, grammar, queries, extraction, scopes, imports, "
            "receivers, test_markers, entrypoints, frameworks, completion, string_literals, types "
            "(docs/plugins/schema.md))"));
}

TEST(EnginePluginSchema, UnknownNestedKey) {
    EXPECT_EQ(load_error(manifest("x", "  queries = { tag = 'queries/tags.scm' },\n")),
              expect("key 'queries.tag' is not a known key (fix: use one of: tags, locals, "
                     "highlights, folds, outline, injections, textobjects, facts "
                     "(docs/plugins/schema.md))"));
}

TEST(EnginePluginSchema, ValueOutsideChoices) {
    EXPECT_EQ(
        load_error(
            manifest("x", "  scopes = { definitions = { { node = 'f', kind = 'func' } } },\n")),
        expect("key 'scopes.definitions[1].kind' is \"func\", not a known value (fix: use one "
               "of: module, namespace, class, struct, interface, trait, enum, enum_member, "
               "function, method, field, property, constant, variable, type_alias)"));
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

TEST(EnginePluginSchema, EngineTooNew) {
    EXPECT_EQ(
        load_error("return { name = 'x', version = '0.1.0', engine = '>=9.1', languages = "
                   "{ { id = 'x', extensions = { '.x' } } }, grammar = { official = 'lua' } }"),
        expect("key 'engine' asks for >=9.1, but this engine is " ULSP_VERSION_STRING
               " (fix: upgrade ulsp, or pin an older version of this plugin)"));
}

TEST(EnginePluginSchema, ExtensionWithoutDot) {
    EXPECT_EQ(
        load_error("return { name = 'x', version = '0.1.0', engine = '>=0.0', languages = "
                   "{ { id = 'x', extensions = { 'lua' } } }, grammar = { official = 'lua' } }"),
        expect("key 'languages[1].extensions[1]' is \"lua\", not an extension (fix: write it "
               "with the leading dot, e.g. \".lua\")"));
}

TEST(EnginePluginSchema, LanguageMatchingNoFile) {
    EXPECT_EQ(load_error("return { name = 'x', version = '0.1.0', engine = '>=0.0', languages = "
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
        load_error("return { name = 'x', version = '0.1.0', engine = '>=0.0', languages = "
                   "{ { id = 'x', extensions = { '.x' } } }, grammar = { official = 'cobol' } }"),
        expect("key 'grammar.official' names \"cobol\", which this engine does not ship "
               "(fix: use one of: " +
               shipped + ")"));
}

TEST(EnginePluginSchema, CommunityGrammarIsValidatedThenRefused) {
    const std::string lua = "return { name = 'x', version = '0.1.0', engine = '>=0.0', languages = "
                            "{ { id = 'x', extensions = { '.x' } } }, grammar = { path = "
                            "'grammar/x.so', symbol = 'tree_sitter_x', abi = { min = 14, max = 15 "
                            "} } }";
    EXPECT_EQ(load_error(lua),
              expect("grammar.path \"grammar/x.so\" asks for a community grammar library, which "
                     "this engine cannot load yet (fix: use grammar = { official = \"<id>\" } for "
                     "now; loading plugin-built grammars is planned (docs/plugins/authoring.md, "
                     "\"Bringing your own grammar\"))"));
    std::string escaping = lua;
    escaping.replace(escaping.find("grammar/x.so"), 12, "../x.so");
    EXPECT_EQ(load_error(escaping),
              expect("key 'grammar.path' is \"../x.so\", not a library inside the plugin dir (fix: "
                     "give a relative path ending in .so, .dylib or .dll, without '..')"));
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

TEST(EnginePluginSchema, RouteArgumentsAreLuaPositions) {
    EXPECT_EQ(
        load_error(manifest("x", "  frameworks = { { name = 'f', routes = { { calls = { 'get' "
                                 "}, path_argument = 0 } } } },\n")),
        expect("key 'frameworks[1].routes[1].path_argument' is 0, not an argument position "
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
}

} // namespace
} // namespace ulsp::plugin
