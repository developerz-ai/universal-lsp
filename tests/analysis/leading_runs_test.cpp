// A pattern's leading run of siblings — `((comment)* @doc . (function ...))` —
// is lifted out of the query tree-sitter runs and read off the tree instead
// (parse/leading_runs.hpp). The lift must change no match: for every official
// query that has such a pattern, tree-sitter running the query as written and
// the lifted query with its runs put back find the same captures, on the
// language's fixture and on random mixes of comments and definitions.
#include "analysis/parse/leading_runs.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/core/error.hpp"
#include "fixture_corpus.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;

parse::LiftedQuery lift_leading_runs(std::string_view query) {
    return parse::lift_leading_runs(query, test::language("javascript").ts_language());
}

TEST(LeadingRuns, MovesTheCaptureOntoTheNodeAndKeepsTheLength) {
    const std::string query = "(identifier) @name\n"
                              "(\n  (comment)* @doc\n  .\n  (function_declaration\n"
                              "    name: (identifier) @name) @definition.function\n"
                              "  (#select-adjacent! @doc @definition.function)\n)\n";
    const auto lifted = lift_leading_runs(query);
    // `(comment)* @doc\n  .\n  ` is 22 bytes: 17 blanks, and ` @doc` after the node.
    EXPECT_EQ(lifted.text, "(identifier) @name\n(\n" + std::string(19, ' ') +
                               "(function_declaration\n"
                               "    name: (identifier) @name) @doc @definition.function\n"
                               "  (#select-adjacent! @doc @definition.function)\n)\n");
    ASSERT_EQ(lifted.runs.size(), 1U);
    EXPECT_EQ(lifted.runs[0].pattern_start, query.find("(\n"));
    EXPECT_EQ(lifted.runs[0].node_type, "comment");
    EXPECT_EQ(lifted.runs[0].capture, "doc");

    const auto alternation = lift_leading_runs("((comment)* @doc . [(a) (b)] (#eq? @doc \"x\"))");
    EXPECT_EQ(alternation.text, "(" + std::string(13, ' ') + "[(a) (b)] @doc (#eq? @doc \"x\"))");
}

TEST(LeadingRuns, OtherShapesAreLeftAsTheyAre) {
    for (const std::string_view query : {
             "((comment)+ @doc . (function_declaration) @f)",  // needs one: not optional
             "((comment)* @doc (function_declaration) @f)",    // no anchor
             "((comment)* . (function_declaration) @f)",       // nothing captured
             "((comment)* @doc . (function_declaration)* @f)", // the node repeats
             "((comment)* @doc . (function_declaration)? @f)",
             "((comment (x))* @doc . (function_declaration) @f)", // not a plain node
             "((comment) @doc . (function_declaration) @f)",
             "(comment)* @doc",
             "(program (comment)* @doc . (function_declaration) @f)", // not at the top
             "((comment)* @doc . (f) @f",                             // does not close
             "((no_such_node)* @doc . (function_declaration) @f)",    // not in the grammar
             "((_)* @doc . (function_declaration) @f)",               // any node
             "((statement)* @doc . (function_declaration) @f)",       // a supertype
             // The run's capture on a node too: lifting would take that one with it.
             "((comment)* @doc . (function_declaration) @doc)",
             "((comment)* @name . (function_declaration name: (identifier) @name))",
             "((comment)* @doc . (function_declaration \"function\" @doc))",
             // An anchor that may be anonymous: no place among the named children.
             "((comment)* @doc . [\"]\"] @close)",
             "((comment)* @doc . [(function_declaration) \")\"] @f)",
         }) {
        const auto lifted = lift_leading_runs(query);
        EXPECT_EQ(lifted.text, query);
        EXPECT_TRUE(lifted.runs.empty()) << query;
    }
}

TEST(LeadingRuns, AQueryWithoutOneCompilesAsBefore) {
    const auto& language = test::language("javascript");
    const parse::CompiledQuery query(language.ts_language(), "(identifier) @name", "plain");
    EXPECT_EQ(query.lead(0).capture, parse::kNoCapture);
}

TEST(LeadingRuns, AnUnknownLeadFailsToCompileAsWritten) {
    const auto& language = test::language("javascript");
    EXPECT_THROW(parse::CompiledQuery(language.ts_language(),
                                      "((no_such_node)* @doc . (function_declaration) @f)",
                                      "unknown lead"),
                 ulsp::core::ConfigError);
}

TEST(LeadingRuns, ACaptureInAPredicateOnlyStillLifts) {
    const auto lifted = lift_leading_runs(
        "((comment)* @doc . (function_declaration) @f (#select-adjacent! @doc @f))");
    EXPECT_EQ(lifted.runs.size(), 1U);
}

// One match as text: pattern, then each capture by name and place, sorted.
using Found = std::vector<std::string>;

std::string describe(std::uint32_t pattern, std::vector<std::string> captures) {
    std::ranges::sort(captures);
    std::string out = std::to_string(pattern) + ':';
    for (const auto& c : captures) {
        out += ' ' + c;
    }
    return out;
}

std::string capture_text(std::string_view name, TSNode node) {
    return std::string(name) + '@' + std::to_string(ts_node_start_byte(node)) + '-' +
           std::to_string(ts_node_end_byte(node));
}

constexpr std::uint32_t kLimit = 1U << 16;

// The query as written, by tree-sitter alone: no predicate, no lift.
Found as_written(const TSQuery* query, TSNode root) {
    const parse::QueryCursorHandle cursor(ts_query_cursor_new());
    ts_query_cursor_set_match_limit(cursor.get(), kLimit);
    ts_query_cursor_exec(cursor.get(), query, root);
    Found out;
    TSQueryMatch match{};
    while (ts_query_cursor_next_match(cursor.get(), &match)) {
        std::vector<std::string> captures;
        captures.reserve(match.capture_count);
        for (const auto& c : std::span(match.captures, match.capture_count)) {
            std::uint32_t length = 0;
            const char* name = ts_query_capture_name_for_id(query, c.index, &length);
            captures.push_back(capture_text({name, length}, c.node));
        }
        out.push_back(describe(match.pattern_index, std::move(captures)));
    }
    EXPECT_FALSE(ts_query_cursor_did_exceed_match_limit(cursor.get()));
    std::ranges::sort(out);
    return out;
}

// The lifted query by tree-sitter, its runs put back from the tree.
Found lifted(const parse::CompiledQuery& query, TSNode root) {
    parse::LeadingRunIndex runs(root);
    const parse::QueryCursorHandle cursor(ts_query_cursor_new());
    ts_query_cursor_set_match_limit(cursor.get(), kLimit);
    ts_query_cursor_exec(cursor.get(), query.get(), root);
    Found out;
    TSQueryMatch match{};
    std::vector<parse::Capture> captures;
    while (ts_query_cursor_next_match(cursor.get(), &match)) {
        captures.clear();
        for (const auto& c : std::span(match.captures, match.capture_count)) {
            captures.push_back({c.index, c.node});
        }
        if (const auto& lead = query.lead(match.pattern_index); lead.capture != parse::kNoCapture) {
            runs.put(lead.capture, lead.type, captures);
        }
        std::vector<std::string> named;
        named.reserve(captures.size());
        for (const auto& c : captures) {
            named.push_back(capture_text(query.capture_name(c.id), c.node));
        }
        out.push_back(describe(match.pattern_index, std::move(named)));
    }
    std::ranges::sort(out);
    return out;
}

struct Mix {
    std::string_view language;
    std::string_view head; // what a file of the language must start with
    std::vector<std::string_view> parts;
};

// Comments of every kind, runs of them, gaps, and the definitions they document.
const std::vector<Mix>& mixes() {
    static const std::vector<Mix> all = [] {
        const std::vector<std::string_view> ecma{"// line\n",
                                                 "/* block */\n",
                                                 "/** doc */\n",
                                                 "\n",
                                                 "let v = 1;\n",
                                                 "function f() {}\n",
                                                 "export function g() {}\n",
                                                 "class C {\n// in\nm() {}\n}\n",
                                                 "export class D {}\n",
                                                 "const h = () => 1;\n",
                                                 "var k = function () {};\n",
                                                 "/* a */ function i() {}\n",
                                                 "x(); // after\n",
                                                 "class E { /* b */ n() {} }\n"};
        return std::vector<Mix>{
            {"javascript", "", ecma},
            {"typescript", "", ecma},
            {"tsx", "", ecma},
            {"go",
             "package p\n",
             {"// line\n", "/* block */\n", "\n", "var v = 1\n", "func F() {}\n",
              "func (r T) M() {}\n", "type T struct{}\n", "/* a */ func G() {}\n"}},
            {"ruby",
             "",
             {"# line\n", "\n", "x = 1\n", "def m; end\n", "def self.s; end\n",
              "class C\n# in\ndef a; end\nend\n", "module M; end\n", "=begin\nb\n=end\n",
              "f # after\n"}},
        };
    }();
    return all;
}

// A language's lifted queries, each beside the same text as tree-sitter compiles
// it: compiled once, run on every file of the language (compiling is most of the cost).
struct BothWays {
    parse::CompiledQuery lifted;
    parse::QueryHandle as_written;
};

std::vector<BothWays> both_ways(const parse::Language& language,
                                const std::vector<std::string_view>& texts) {
    std::vector<BothWays> out;
    for (const std::string_view text : texts) {
        if (parse::lift_leading_runs(text, language.ts_language()).runs.empty()) {
            continue;
        }
        parse::CompiledQuery lifted(language.ts_language(), text, "lifted");
        std::uint32_t offset = 0;
        TSQueryError error = TSQueryErrorNone;
        parse::QueryHandle query(ts_query_new(language.ts_language(), text.data(),
                                              static_cast<std::uint32_t>(text.size()), &offset,
                                              &error));
        EXPECT_NE(query.get(), nullptr) << "query error at byte " << offset;
        out.push_back({std::move(lifted), std::move(query)});
    }
    return out;
}

std::vector<BothWays> both_ways(const parse::Language& language) {
    const auto& spec = language.spec();
    return both_ways(language, {spec.rules.tags_query.view(), spec.rules.facts_query.view()});
}

void expect_same(const parse::Language& language, const std::vector<BothWays>& queries,
                 std::string_view text, const std::string& where) {
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const TSNode root = ts_tree_root_node(tree.get());
    for (const auto& query : queries) {
        EXPECT_EQ(lifted(query.lifted, root), as_written(query.as_written.get(), root)) << where;
    }
}

TEST(LeadingRuns, OfficialQueriesFindWhatTheyFindAsWritten) {
    std::size_t lifted_queries = 0;
    for (const auto& sample : test::fixture_corpus(ULSP_ANALYSIS_FIXTURES)) {
        const auto& language = test::language(sample.language);
        const auto& spec = language.spec();
        for (const std::string_view q :
             {spec.rules.tags_query.view(), spec.rules.facts_query.view()}) {
            lifted_queries +=
                parse::lift_leading_runs(q, language.ts_language()).runs.empty() ? 0U : 1U;
        }
        expect_same(language, both_ways(language), sample.source, sample.language + " fixture");
    }
    EXPECT_GE(lifted_queries, 5U) << "the official doc-comment patterns are no longer lifted";
}

TEST(LeadingRuns, RandomMixesOfCommentsAndDefinitions) {
    std::mt19937 random(20261219); // NOLINT(cert-msc32-c,cert-msc51-cpp): reproducible on purpose
    for (const auto& mix : mixes()) {
        const auto& language = test::language(mix.language);
        const auto queries = both_ways(language);
        std::uniform_int_distribution<std::size_t> pick(0, mix.parts.size() - 1);
        for (int file = 0; file < 40; ++file) {
            std::string text(mix.head);
            for (int part = 0; part < 30; ++part) {
                text += mix.parts[pick(random)];
            }
            expect_same(language, queries, text, std::string(mix.language) + " mix:\n" + text);
        }
    }
}

// One query whose runs are of two types, and a run's type that is itself the
// node another run stands before: functions after comments, statements after
// functions.
TEST(LeadingRuns, RunsOfTwoTypesBeforeEachOther) {
    const auto& language = test::language("javascript");
    const auto queries = both_ways(language, {"((comment)* @doc . (function_declaration) @f)\n"
                                              "((function_declaration)* @fs . "
                                              "(expression_statement) @s)\n"});
    ASSERT_EQ(queries.size(), 1U);
    for (const std::string_view text : {"// a\n// b\nfunction f() {}\nfunction g() {}\nx();\n",
                                        "// a\nfunction f() {}\n// b\nfunction g() {}\nx();\n",
                                        "x();\n// a\nfunction f() {}\n"}) {
        expect_same(language, queries, text, std::string(text));
    }
}

// Run on one node, a pattern matches that node with no run: its siblings are
// outside the subtree tree-sitter reads.
TEST(LeadingRuns, ARunBeforeTheRootIsOutOfReach) {
    const auto& language = test::language("javascript");
    const auto queries = both_ways(language, {"((comment)* @doc . (function_declaration) @f)"});
    ASSERT_EQ(queries.size(), 1U);
    const std::string_view text = "// a\n// b\nfunction f() {}\n";
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const TSNode function = ts_node_named_child(ts_tree_root_node(tree.get()), 2);
    ASSERT_STREQ(ts_node_type(function), "function_declaration");
    const auto found = lifted(queries[0].lifted, function);
    EXPECT_EQ(found, as_written(queries[0].as_written.get(), function));
    EXPECT_EQ(found.size(), 1U);
}

} // namespace
