// Predicates and directives tree-sitter leaves to the host, run bounds, and
// the one-run-per-thread cursor rule.
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using parse::CompiledQuery;

class QueryRunner : public ::testing::Test {
protected:
    std::vector<std::string> names(std::string_view query_source, std::string_view text,
                                   const parse::RunOptions& options = {}) {
        source_ = std::string(text);
        tree_ = parse::parse({.language = lang().ts_language(),
                              .bytes = source_,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {})
                    .value();
        query_.emplace(lang().ts_language(), query_source, "test query");
        std::vector<std::string> out;
        last_ = parse::run_query(*query_, ts_tree_root_node(tree_.get()), source_, options,
                                 [&](const parse::Match& m) {
                                     for (const auto& c : m.captures) {
                                         if (query_->capture_name(c.id) == "name") {
                                             out.emplace_back(parse::node_text(c.node, source_));
                                         }
                                     }
                                 });
        return out;
    }

    static const parse::Language& lang() { return test::language("python"); }

    std::string source_;
    parse::TreeHandle tree_;
    std::optional<CompiledQuery> query_;
    parse::RunResult last_;
};

constexpr std::string_view kDefs = "def alpha(): pass\ndef beta(): pass\ndef gamma(): pass\n";

TEST_F(QueryRunner, TextPredicatesFilterMatches) {
    using V = std::vector<std::string>;
    EXPECT_EQ(names(R"((function_definition name: (identifier) @name (#eq? @name "beta")))", kDefs),
              V{"beta"});
    EXPECT_EQ(
        names(R"((function_definition name: (identifier) @name (#not-eq? @name "beta")))", kDefs),
        (V{"alpha", "gamma"}));
    EXPECT_EQ(
        names(R"((function_definition name: (identifier) @name (#match? @name "^[ab]")))", kDefs),
        (V{"alpha", "beta"}));
    EXPECT_EQ(
        names(
            R"((function_definition name: (identifier) @name (#not-match? @name "^(alpha|gamma)$")))",
            kDefs),
        V{"beta"});
    EXPECT_EQ(
        names(R"((function_definition name: (identifier) @name (#any-of? @name "gamma" "alpha")))",
              kDefs),
        (V{"alpha", "gamma"}));
}

TEST_F(QueryRunner, APatternOfWordsIsMatchedAsTheRegexItIs) {
    using V = std::vector<std::string>;
    constexpr std::string_view kCases =
        "def set(): pass\ndef SET(): pass\ndef Set2(): pass\ndef list(): pass\ndef unset(): pass\n";
    const auto matched = [&](const std::string& pattern) {
        return names("((function_definition name: (identifier) @name) (#match? @name \"" + pattern +
                         "\"))",
                     kCases);
    };
    // Every letter in either case, as CMake's commands are written; a digit has none.
    EXPECT_EQ(matched("^[sS][eE][tT]$"), (V{"set", "SET"}));
    EXPECT_EQ(matched("^([sS][eE][tT]2|[lL][iI][sS][tT])$"), (V{"Set2", "list"}));
    // Only some of them, or a class of two letters.
    EXPECT_EQ(matched("^([sS]et|list)$"), (V{"set", "list"}));
    EXPECT_EQ(matched("^[sl][eE]t$"), V{"set"});
    // Without a group `^` is of the first alone, and `$` of the last.
    EXPECT_EQ(matched("^S|set$"), (V{"set", "SET", "Set2", "unset"}));
}

TEST_F(QueryRunner, NeovimPredicatesTheBreadthGrammarsShip) {
    // Upstream highlights.scm files carry Neovim's #lua-match? (a Lua pattern)
    // and #has-ancestor?; semantic tokens compile every grammar's highlights.
    using V = std::vector<std::string>;
    constexpr std::string_view kMixed =
        "def ALPHA_1(): pass\ndef beta(): pass\nclass K:\n    def gamma(self): pass\n";
    EXPECT_EQ(names(R"((function_definition name: (identifier) @name)"
                    R"( (#lua-match? @name "^[%u][%u%d_]+$")))",
                    kMixed),
              V{"ALPHA_1"});
    EXPECT_EQ(names(R"((function_definition name: (identifier) @name (#lua-match? @name "^%l")))",
                    kMixed),
              (V{"beta", "gamma"}));
    EXPECT_EQ(names(R"((function_definition name: (identifier) @name)"
                    R"( (#has-ancestor? @name class_definition)))",
                    kMixed),
              V{"gamma"});
    EXPECT_EQ(names(R"((function_definition name: (identifier) @name)"
                    R"( (#not-has-ancestor? @name class_definition decorated_definition)))",
                    kMixed),
              (V{"ALPHA_1", "beta"}));
}

TEST_F(QueryRunner, HasParentLooksOneNodeUp) {
    using V = std::vector<std::string>;
    constexpr std::string_view kMixed = "a = b\nf(c)\ng(d=e)\n";
    EXPECT_EQ(names(R"(((identifier) @name (#has-parent? @name assignment)))", kMixed),
              (V{"a", "b"}));
    EXPECT_EQ(names(R"(((identifier) @name (#not-has-parent? @name assignment call)))", kMixed),
              (V{"c", "d", "e"}));
    EXPECT_EQ(names(R"(((identifier) @name (#has-parent? @name expression_statement)))", kMixed),
              V{});
}

// A field that stands after what a pattern lists: asked of a match, not waited for.
TEST_F(QueryRunner, HasFieldAsksForAChildInAField) {
    using V = std::vector<std::string>;
    constexpr std::string_view kTyped = "a = 1\nb: int = 2\nc: int\n";
    EXPECT_EQ(
        names(R"(((assignment left: (identifier) @name) @_a (#has-field? @_a type)))", kTyped),
        (V{"b", "c"}));
    EXPECT_EQ(
        names(R"(((assignment left: (identifier) @name) @_a (#has-field? @_a right)))", kTyped),
        (V{"a", "b"}));
    EXPECT_THROW(
        CompiledQuery(lang().ts_language(), R"(((assignment) @c (#has-field? @c kind)))", "q"),
        ulsp::core::ConfigError);
}

// What one climb found out is what the next ones say, each by its own predicate's types.
TEST_F(QueryRunner, HasAncestorIsAnsweredForEachNodeAndPredicate) {
    using V = std::vector<std::string>;
    constexpr std::string_view text = "def f():\n    a(b)\n    class C:\n        c(d)\ne(g)\n";
    EXPECT_EQ(names("((identifier) @name (#has-ancestor? @name class_definition))", text),
              (V{"C", "c", "d"}));
    EXPECT_EQ(names("((identifier) @name (#not-has-ancestor? @name class_definition))", text),
              (V{"f", "a", "b", "e", "g"}));
    EXPECT_EQ(names("((identifier) @name (#has-ancestor? @name class_definition))\n"
                    "((identifier) @name"
                    " (#not-has-ancestor? @name argument_list function_definition))",
                    text),
              (V{"C", "c", "d", "e"}));
}

TEST_F(QueryRunner, HasAncestorThroughSkipsOneNodeTypeOnly) {
    // The first ancestor not of the first type is of one of the rest: `a()()`
    // and `b()` stand in their statements, `c()` in an assignment, `e()` in an
    // argument list.
    using V = std::vector<std::string>;
    EXPECT_EQ(names(R"(((call function: (identifier) @name) @_c)"
                    R"( (#has-ancestor-through? @_c call expression_statement)))",
                    "a()()\nb()\nx = c()\nd(e())\n"),
              (V{"a", "b", "d"}));
    EXPECT_THROW(
        CompiledQuery(lang().ts_language(), R"(((call) @c (#has-ancestor-through? @c call)))", "q"),
        ulsp::core::ConfigError);
}

TEST(LuaPattern, TranslatesToAnEquivalentRegex) {
    EXPECT_EQ(parse::lua_pattern_to_regex("^[%u@][%u%d_]+$"), "^[A-Z@][A-Z0-9_]+$");
    EXPECT_EQ(parse::lua_pattern_to_regex("[-][-][-][%s]*@"), R"([-][-][-][\s]*@)");
    EXPECT_EQ(parse::lua_pattern_to_regex("^#!/"), "^#!/");
    EXPECT_EQ(parse::lua_pattern_to_regex("a.-b"), "a.*?b");
    EXPECT_EQ(parse::lua_pattern_to_regex("%a%w%.%%"), R"([A-Za-z][A-Za-z0-9]\.%)");
    // Parentheses group in both; regex-only specials are literal in Lua.
    EXPECT_EQ(parse::lua_pattern_to_regex("(x)|{y}"), R"((x)\|\{y\})");
    EXPECT_THROW(static_cast<void>(parse::lua_pattern_to_regex("%b()")), ulsp::core::ConfigError);
}

TEST_F(QueryRunner, UnknownPredicateIsRejectedAtCompileTime) {
    EXPECT_THROW(
        CompiledQuery(lang().ts_language(), R"(((identifier) @name (#frobnicate? @name)))", "q"),
        ulsp::core::ConfigError);
    EXPECT_THROW(CompiledQuery(lang().ts_language(), R"(((identifier) @name (#is? special)))", "q"),
                 ulsp::core::ConfigError);
}

TEST_F(QueryRunner, StripCutsEitherEndAndNothingBetween) {
    const CompiledQuery q(lang().ts_language(),
                          R"(((comment) @a (#strip! @a ":\\s*$"))
           ((comment) @a (#strip! @a "^:") (#strip! @a "[?!]$"))
           ((comment) @a (#strip! @a ":"))
           ((comment) @a (#strip! @a "^\"|\"$")))",
                          "q");
    const auto left = [&](std::uint32_t pattern, std::string_view text) {
        const auto cut = q.cut(pattern, q.capture_id("a"), text);
        return std::string(text.substr(cut.front, text.size() - cut.front - cut.back));
    };
    EXPECT_EQ(left(0, "age: "), "age");
    EXPECT_EQ(left(0, "age:\n"), "age");
    EXPECT_EQ(left(0, "a: b: "), "a: b");
    EXPECT_EQ(left(0, ": age"), ": age") << "neither end";
    EXPECT_EQ(left(0, ": "), "") << "all of it";
    EXPECT_EQ(left(1, ":open?"), "open");
    EXPECT_EQ(left(2, "a:b:c"), "a:b:c") << "a match between the ends";
    EXPECT_EQ(left(2, "a:b:"), "a:b");
    EXPECT_EQ(left(2, ":a:b:"), "a:b");
    EXPECT_EQ(left(2, ":"), "");
    EXPECT_EQ(left(3, "\"x\""), "x") << "both ends, as strip()";
    EXPECT_EQ(left(3, "\"x"), "x");
    EXPECT_EQ(left(3, "x\""), "x");
}

TEST_F(QueryRunner, StripAndSetDirectives) {
    const CompiledQuery q(
        lang().ts_language(),
        R"(((comment) @doc (#strip! @doc "^#\\s*") (#set! kind "note") (#set! flag)))", "q");
    EXPECT_EQ(q.strip(0, q.capture_id("doc"), "#   hello"), "hello");
    const auto doc = q.capture_id("doc");
    EXPECT_EQ(q.cut(0, doc, "#   hello").front, 4U);
    EXPECT_EQ(q.cut(0, doc, "#   hello").back, 0U);
    EXPECT_EQ(q.cut(0, doc, "a # b").front, 0U);
    EXPECT_EQ(q.property(0, "kind"), "note");
    EXPECT_EQ(q.property(0, "flag"), "");
    EXPECT_FALSE(q.property(0, "absent").has_value());
}

TEST_F(QueryRunner, SelectAdjacentDropsDetachedComments) {
    source_ = "# detached\n\n# attached\ndef f(): pass\n";
    auto tree = parse::parse({.language = lang().ts_language(),
                              .bytes = source_,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {});
    const CompiledQuery q(
        lang().ts_language(),
        R"(((comment)* @doc . (function_definition) @def (#select-adjacent! @doc @def)))", "q");
    std::vector<std::string> docs;
    (void)parse::run_query(q, ts_tree_root_node(tree.value().get()), source_, {},
                           [&](const parse::Match& m) {
                               docs.clear();
                               for (const auto& c : m.captures) {
                                   if (c.id == q.capture_id("doc")) {
                                       docs.emplace_back(parse::node_text(c.node, source_));
                                   }
                               }
                           });
    EXPECT_EQ(docs, std::vector<std::string>{"# attached"});
}

TEST_F(QueryRunner, APatternOfAnyNodeCanBeTurnedOff) {
    // Upstream's ts_query_disable_pattern goes on counting it: a run then reads an entry that was
    // taken out of the query's array. A debug build stops at an assertion; a release build finds
    // the entry still in memory, and spends time on it. No query we ship has such a pattern.
    const std::vector<std::string_view> off{"local.reference"};
    EXPECT_EQ(names("(_) @local.reference", kDefs), std::vector<std::string>{});
    query_->disable_patterns_of(off);
    int matches = 0;
    const auto count = [&](const parse::Match&) { ++matches; };
    (void)parse::run_query(*query_, ts_tree_root_node(tree_.get()), source_, {}, count);
    EXPECT_EQ(matches, 0);

    EXPECT_EQ(names("(_) @local.reference\n(function_definition name: (_) @name)", kDefs).size(),
              3U);
    query_->disable_patterns_of(off);
    (void)parse::run_query(*query_, ts_tree_root_node(tree_.get()), source_, {}, count);
    EXPECT_EQ(matches, 3); // the functions, and nothing of the other
}

TEST_F(QueryRunner, HittingTheMatchLimitIsReported) {
    std::string text;
    for (int i = 0; i < 20; ++i) {
        text += "# c\n";
    }
    text += "def f(): pass\n";
    // Every comment starts a match that waits for the definition after them all.
    (void)names(R"(((comment) @c (function_definition name: (identifier) @name)))", text,
                {.match_limit = 2, .stop = {}, .locals = nullptr});
    EXPECT_TRUE(last_.exceeded_match_limit);
    (void)names(R"((function_definition name: (identifier) @name))", kDefs);
    EXPECT_FALSE(last_.exceeded_match_limit);
}

TEST_F(QueryRunner, TheMatchLimitHoldsAfterARunWithAHigherOne) {
    std::string text;
    for (int i = 0; i < 20; ++i) {
        text += "# c\n";
    }
    text += "def f(): pass\n";
    constexpr const char* query =
        R"(((comment) @c (function_definition name: (identifier) @name)))";
    for (const std::uint32_t limit : {4096U, 2U, 4096U, 2U}) {
        (void)names(query, text, {.match_limit = limit, .stop = {}, .locals = nullptr});
        EXPECT_EQ(last_.exceeded_match_limit, limit == 2U) << limit;
    }
}

TEST_F(QueryRunner, RunningAQueryInsideAMatchCallbackIsAnInvariantError) {
    source_ = std::string(kDefs);
    auto tree = parse::parse({.language = lang().ts_language(),
                              .bytes = source_,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {});
    const CompiledQuery q(lang().ts_language(), "(identifier) @name", "q");
    const TSNode root = ts_tree_root_node(tree.value().get());
    EXPECT_THROW((void)parse::run_query(q, root, source_, {},
                                        [&](const parse::Match&) {
                                            (void)parse::run_query(q, root, source_, {},
                                                                   [](const parse::Match&) {});
                                        }),
                 ulsp::core::InvariantError);
    // The lease is released on unwind: the cursor is usable again.
    EXPECT_NO_THROW((void)parse::run_query(q, root, source_, {}, [](const parse::Match&) {}));
}

} // namespace
