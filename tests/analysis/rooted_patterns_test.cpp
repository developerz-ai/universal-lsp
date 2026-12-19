// Patterns that start at the tree's root run apart from the rest, with the
// cursor kept at the root's depth (parse/rooted_patterns.hpp). The division
// must change no match: for every language that has such patterns, the two
// runs together find exactly what the undivided query finds — on its fixture,
// and on broken text, where error recovery can put the root's type anywhere.
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/rooted_patterns.hpp"
#include "fixture_corpus.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using parse::split_rooted_patterns;

TEST(RootedPatterns, DividesByTheFirstNodeOfEachPattern) {
    const auto parts = split_rooted_patterns("(identifier) @name\n"
                                             "(program (import) @import)\n"
                                             "((program [(a) (b)] @x) (#eq? @x \"y\"))\n"
                                             "[(a) (b)] @both\n"
                                             "(call (program) @inner)\n",
                                             "program");
    EXPECT_EQ(parts.anywhere, "(identifier) @name\n[(a) (b)] @both\n(call (program) @inner)\n");
    EXPECT_EQ(parts.rooted,
              "(program (import) @import)\n((program [(a) (b)] @x) (#eq? @x \"y\"))\n");
}

TEST(RootedPatterns, ReadsStringsCommentsAndWhatFollowsAPattern) {
    const auto parts =
        split_rooted_patterns("; (program) in a comment\n"
                              "(string \")(\" @s) ; a bracket in a string\n"
                              "(program\n  ; ) not the end\n  (a \"\\\")\") @a) @root\n"
                              "\"let\" @keyword\n"
                              "(comment)* @doc\n",
                              "program");
    EXPECT_EQ(parts.anywhere, "(string \")(\" @s)\n\"let\" @keyword\n(comment)* @doc\n");
    EXPECT_EQ(parts.rooted, "(program\n  ; ) not the end\n  (a \"\\\")\") @a) @root\n");
}

TEST(RootedPatterns, ANameThatOnlyStartsWithTheRootTypeIsNotTheRoot) {
    EXPECT_TRUE(split_rooted_patterns("(program_item (a))\n(module/program (b))", "program")
                    .rooted.empty());
    EXPECT_TRUE(split_rooted_patterns("((comment) . (program))", "program").rooted.empty());
}

TEST(RootedPatterns, ARootThatMayBeAbsentOrHasANodeBesideItIsNotDivided) {
    // Without the optional root the rest of the pattern still matches, at any
    // depth: kept at the root's depth, those matches would be lost.
    for (const std::string_view pattern :
         {"((program)? (expression_statement (identifier) @name) @reference.read)",
          "((program)* (identifier) @name)", "((program (a)) (b) @b)", "(program (a))? @maybe",
          "(program (a))* @many", "((program (a)) @x)? @maybe", "((program (a)) \"token\")"}) {
        const auto parts =
            split_rooted_patterns(std::string("(c) @c\n") + std::string(pattern), "program");
        EXPECT_TRUE(parts.rooted.empty()) << pattern;
    }
    // A root that must be there, with what may stand beside it.
    const auto parts = split_rooted_patterns(
        "(c) @c\n((program (a) @a) @root ; the whole file\n (#eq? @a \"x\") (#set! k \"v\"))",
        "program");
    EXPECT_EQ(parts.rooted,
              "((program (a) @a) @root ; the whole file\n (#eq? @a \"x\") (#set! k \"v\"))\n");
}

// The first of them as the cursor runs it: a top-level read is found, and so
// is one inside a function, which a run kept at the root's depth never sees.
TEST(RootedPatterns, AnOptionalRootStillMatchesBelowTheRoot) {
    const auto& language = test::language("javascript");
    const parse::CompiledQuery whole(language.ts_language(),
                                     "((program)? (expression_statement (identifier) @name) @read)",
                                     "optional root");
    const std::string_view text = "top;\nfunction f() { inner; }\n";
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const auto reads = [&](std::uint32_t max_start_depth) {
        parse::RunOptions options;
        options.max_start_depth = max_start_depth;
        std::vector<std::string> names;
        (void)parse::run_query(whole, ts_tree_root_node(tree.get()), text, options,
                               [&](const parse::Match& m) {
                                   for (const auto& c : m.captures) {
                                       if (whole.capture_name(c.id) == "name") {
                                           names.emplace_back(parse::node_text(c.node, text));
                                       }
                                   }
                               });
        std::ranges::sort(names);
        names.erase(std::ranges::unique(names).begin(), names.end());
        return names;
    };
    EXPECT_EQ(reads(parse::RunOptions{}.max_start_depth),
              (std::vector<std::string>{"inner", "top"}));
    const auto at_the_root = reads(0);
    EXPECT_EQ(std::ranges::count(at_the_root, "inner"), 0) << "what dividing it would lose";
    EXPECT_TRUE(
        split_rooted_patterns(
            "(c) @c\n((program)? (expression_statement (identifier) @name) @read)", "program")
            .rooted.empty());
}

TEST(RootedPatterns, TextItCannotReadStaysWhole) {
    // Undivided is slower, never wrong.
    for (const std::string_view query :
         {"_ @any\n(program (a))", "(program (a)", "(program (a))\n(b \"unterminated)",
          "(program (a)) . (b)"}) {
        const auto parts = split_rooted_patterns(query, "program");
        EXPECT_EQ(parts.anywhere, query);
        EXPECT_TRUE(parts.rooted.empty());
    }
    EXPECT_EQ(split_rooted_patterns("(program (a))", "").anywhere, "(program (a))");
    EXPECT_EQ(split_rooted_patterns("(a) @b", "program").anywhere, "(a) @b");
}

TEST(RootedPatterns, RootTypeIsTheGrammarsStartRule) {
    EXPECT_EQ(parse::root_node_type(test::language("typescript").ts_language()), "program");
    EXPECT_EQ(parse::root_node_type(test::language("go").ts_language()), "source_file");
    EXPECT_EQ(parse::root_node_type(test::language("python").ts_language()), "module");
}

// One match as text: its captures by name and place. What the extractor asks
// for itself (`_root`, `_type_parameters`) is no match of the language's query.
using Found = std::vector<std::string>;

void collect(const parse::CompiledQuery& query, TSNode root, std::string_view text,
             std::uint32_t max_start_depth, const parse::LocalsIndex* locals, Found& found,
             bool* root_type_nested = nullptr) {
    parse::RunOptions options;
    options.match_limit = 1U << 20U;
    options.max_start_depth = max_start_depth;
    options.locals = locals; // `#is? local` decides with real bindings
    const auto result = parse::run_query(query, root, text, options, [&](const parse::Match& m) {
        std::vector<std::string> captures;
        for (const auto& c : m.captures) {
            if (query.capture_name(c.id) == "_type_parameters") {
                return;
            }
            if (query.capture_name(c.id) == "_root") {
                if (root_type_nested != nullptr && !ts_node_eq(c.node, root)) {
                    *root_type_nested = true;
                }
                return;
            }
            captures.push_back(std::string(query.capture_name(c.id)) + "@" +
                               std::to_string(ts_node_start_byte(c.node)) + "-" +
                               std::to_string(ts_node_end_byte(c.node)));
        }
        std::ranges::sort(captures);
        std::string match;
        for (const auto& c : captures) {
            match += c + " ";
        }
        found.push_back(std::move(match));
    });
    ASSERT_FALSE(result.exceeded_match_limit);
}

void expect_same_matches(const parse::Language& language, const parse::CompiledQuery& whole,
                         std::string_view text) {
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const TSNode root = ts_tree_root_node(tree.get());
    const auto unlimited = parse::RunOptions{}.max_start_depth;

    // The locals index, as extract/file_facts.cpp builds it before either run.
    const auto queries = language.queries();
    std::optional<parse::LocalsIndex> locals;
    if (const auto* q = queries.locals()) {
        parse::RunOptions options;
        options.match_limit = 1U << 20U;
        parse::RunResult result;
        locals.emplace(parse::LocalsIndex::build(*q, root, text, options, result));
    }
    const parse::LocalsIndex* index = locals ? &*locals : nullptr;

    Found expected;
    collect(whole, root, text, unlimited, index, expected);

    // As extract/file_facts.cpp runs them.
    Found actual;
    bool root_type_nested = false;
    collect(queries.extraction(), root, text, unlimited, index, actual, &root_type_nested);
    collect(*queries.rooted(), root, text, root_type_nested ? unlimited : 0, index, actual);
    if (queries.has_routes()) {
        collect(queries.routes(), root, text, unlimited, index, actual);
    }
    if (queries.has_routes() && queries.routes(text) == nullptr) {
        // Skipped by its text (parse/route_patterns.hpp): no route may be in it.
        const auto& routes = queries.routes();
        parse::RunOptions options;
        options.match_limit = 1U << 20U;
        (void)parse::run_query(routes, root, text, options, [&](const parse::Match& m) {
            for (const auto& c : m.captures) {
                const auto name = routes.capture_name(c.id);
                EXPECT_TRUE(name != "definition.route" && name != "route.rails")
                    << "a route in text its pattern's `route.text` rules out:\n"
                    << text;
            }
        });
    }

    std::ranges::sort(expected);
    std::ranges::sort(actual);
    EXPECT_EQ(expected, actual) << "in:\n" << text;
}

TEST(RootedPatterns, DividedRunsFindWhatTheWholeQueryFinds) {
    std::size_t divided = 0;
    for (const auto& sample : test::fixture_corpus(ULSP_ANALYSIS_FIXTURES)) {
        const auto& language = test::language(sample.language);
        if (language.queries().rooted() == nullptr) {
            continue;
        }
        ++divided;
        SCOPED_TRACE("language " + sample.language);
        const auto& spec = language.spec();
        const std::string tags(spec.rules.tags_query.empty() ? spec.grammar->tags_query
                                                             : spec.rules.tags_query.view());
        const parse::CompiledQuery whole(language.ts_language(),
                                         tags + '\n' + std::string(spec.rules.facts_query.view()),
                                         sample.language + " whole query");

        expect_same_matches(language, whole, sample.source);
        // The root's type inside itself, as far as text can ask for it.
        expect_same_matches(language, whole, sample.source + "\n{\n" + sample.source + "\n}\n");
        expect_same_matches(language, whole, "(" + sample.source);
        if (sample.language == "lua") {
            // Lua's rules at the root ask `#is? local`: a local assigned
            // again, and a global beside it, must come out as they do whole.
            expect_same_matches(language, whole, "local n = 0\nn = 1\nm = 2\nM.v = 3\n");
        }
        for (std::uint32_t seed = 1; seed <= 12; ++seed) {
            std::mt19937 rng(seed);
            std::string text = sample.source;
            for (int i = 0; i < 6; ++i) {
                const auto at = std::uniform_int_distribution<std::size_t>(0, text.size() - 1)(rng);
                constexpr std::string_view kBytes = "(){}[]\"'`;,\n";
                if ((rng() & 1U) != 0) {
                    text.insert(at, 1, kBytes[rng() % kBytes.size()]);
                } else {
                    text.erase(at, 1 + (rng() % 12));
                }
            }
            expect_same_matches(language, whole, text);
        }
    }
    // TypeScript, TSX, JavaScript, Lua, Go, C and Ruby have such patterns today.
    EXPECT_GE(divided, 4U);
}

} // namespace
