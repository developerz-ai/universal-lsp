// What the queries of an extraction cost at the nodes they have nothing to say about, which are
// most of a tree. In steps (steps.hpp); the patched query.c (cmake/patches/tree-sitter-query.cmake)
// is among what is counted.
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "steps.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

/// Every node of the tree of `root`, by a cursor. How many there are.
std::uint32_t walk(TSNode root) {
    parse::TreeCursor cursor(root);
    std::uint32_t nodes = 1;
    for (;;) {
        if (ts_tree_cursor_goto_first_child(cursor.get())) {
            ++nodes;
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return nodes;
            }
        }
        ++nodes;
    }
}

parse::TreeHandle parsed(const parse::Language& language, std::string_view text) {
    return parse::parse({.language = language.ts_language(),
                         .bytes = text,
                         .old_tree = nullptr,
                         .included_ranges = {}},
                        {})
        .value();
}

// Against a cursor's walk of the same tree.
TEST(QuerySteps, ANodeThatConcernsNoPatternIsPassedBy) {
    std::string text;
    for (int i = 0; i < 300; ++i) {
        const auto n = std::to_string(i);
        text += "function f" + n + "(a, b) {\n  return g(a, " + n + ") + { b, c: [h(a)] }.c;\n}\n";
    }
    const auto& language = test::language("javascript");
    const auto tree = parsed(language, text);
    const TSNode root = ts_tree_root_node(tree.get());
    const auto walked = ulsp::test::steps_of([&] { EXPECT_GT(walk(root), 10000U); });
    // Several patterns, for a query has them, and none that a node of the text starts.
    const parse::CompiledQuery query(language.ts_language(),
                                     "(class_declaration name: (_) @name) @class\n"
                                     "(import_statement source: (string) @from)\n"
                                     "(template_string) @template\n(regex) @regex\n",
                                     "query_steps_test");
    int matches = 0;
    const auto run = ulsp::test::steps_of([&] {
        (void)parse::run_query(query, root, text, {}, [&](const parse::Match&) { ++matches; });
    });
    EXPECT_EQ(matches, 0);
    EXPECT_LE(run, 2 * walked) << "a cursor takes " << walked << " steps over the tree";
}

// `x0 + x1 + ...`: the first of N names is N levels down, and C# asks of each that it is in none
// of three things, anywhere above it.
TEST(QuerySteps, TheTermsOfASumAreNotEachLookedAboveToTheTop) {
    const auto& csharp = test::language("csharp");
    const parse::CompiledQuery query(csharp.ts_language(),
                                     "((identifier) @name (#not-has-ancestor? @name qualified_name"
                                     " using_directive type_parameter_list))",
                                     "query_steps_test");
    const auto cost = [&](int terms) {
        std::string text = "class C { void f() { g(x0";
        for (int i = 1; i < terms; ++i) {
            text += " + x" + std::to_string(i);
        }
        text += "); } }";
        const auto tree = parsed(csharp, text);
        const parse::ParentCache parents; // as an extraction has one
        int names = 0;
        const auto steps = ulsp::test::steps_of([&] {
            (void)parse::run_query(query, ts_tree_root_node(tree.get()), text, {},
                                   [&](const parse::Match&) { ++names; });
        });
        EXPECT_GE(names, terms);
        return steps;
    };
    EXPECT_LE(ulsp::test::growth(cost, 100), ulsp::test::linear);
}

// Ruby asks of a call in 29 patterns that it has no receiver: one answer for all of them. Against
// patterns that ask it by two lists of fields in turn, each of which ends at the receiver: every
// one of those looks for it.
TEST(QuerySteps, AFieldThatANodeMustNotHaveIsLookedForOnce) {
    std::string text = "run(1, b)\n";
    for (int i = 0; i < 300; ++i) {
        text += "a.run(1, b)\n";
    }
    const auto& ruby = test::language("ruby");
    const auto tree = parsed(ruby, text);
    const auto cost = [&](const std::string& every_other) {
        std::string patterns;
        for (int i = 0; i < 32; ++i) {
            patterns += "(call !receiver " + (i % 2 == 0 ? "" : every_other) +
                        " method: (identifier) @c" + std::to_string(i) + ")\n";
        }
        const parse::CompiledQuery query(ruby.ts_language(), patterns, "query_steps_test");
        int matches = 0;
        const auto steps = ulsp::test::steps_of([&] {
            (void)parse::run_query(query, ts_tree_root_node(tree.get()), text, {},
                                   [&](const parse::Match&) { ++matches; });
        });
        EXPECT_EQ(matches, 32) << "the call without a receiver";
        return steps;
    };
    const auto once = cost("");
    const auto each = cost("!block");
    EXPECT_LE(once, each - each / 20) << "looked for by each pattern " << each << " steps";
}

// `let x: T0 | T1 = ""`: a match for each thing that the value may be waits behind the name, and
// another pattern starts at each type between them. Those that wait stay as they are.
TEST(QuerySteps, MatchesThatWaitAreNotComparedAtEveryNode) {
    constexpr int kTypes = 300;
    std::string text = "let x: T";
    for (int i = 1; i < kTypes; ++i) {
        text += " | T" + std::to_string(i);
    }
    text += " = '';\n";
    const auto& typescript = test::language("typescript");
    const auto tree = parsed(typescript, text);
    const auto cost = [&](int ways) {
        std::string patterns = "(type_identifier) @type\n"
                               "(variable_declarator name: (identifier) @name value: [";
        for (int i = 0; i < ways; ++i) {
            patterns += "(string) ";
        }
        const parse::CompiledQuery query(typescript.ts_language(), patterns + "])",
                                         "query_steps_test");
        int matches = 0;
        const auto steps = ulsp::test::steps_of([&] {
            (void)parse::run_query(query, ts_tree_root_node(tree.get()), text, {},
                                   [&](const parse::Match&) { ++matches; });
        });
        EXPECT_EQ(matches, kTypes + 1);
        return steps;
    };
    EXPECT_LE(ulsp::test::growth(cost, 4), ulsp::test::linear);
}

// What a constant of the top may hold is a list of twenty kinds. Its patterns start at the root,
// where they are run apart (parse/rooted_patterns.hpp): one that starts at the declaration and asks
// for its parent has twenty matches open behind the name of each local one.
TEST(QuerySteps, ALocalConstantIsNoConcernOfThoseOfTheTop) {
    for (const auto* id : {"typescript", "tsx", "javascript"}) {
        const auto& language = test::language(id);
        const auto cost = [&](std::string_view declares) {
            std::string text = "export function f(b) {\n";
            for (int i = 0; i < 300; ++i) {
                text += "  " + std::string(declares) + "a" + std::to_string(i) + " = b;\n";
            }
            text += "}\n";
            const auto tree = parsed(language, text);
            const parse::ParentCache parents; // as an extraction has one
            return ulsp::test::steps_of([&] {
                (void)parse::run_query(language.queries().extraction(),
                                       ts_tree_root_node(tree.get()), text, {},
                                       [](const parse::Match&) {});
            });
        };
        (void)cost(""); // the first compiles the language's queries
        const auto assigned = cost("");
        EXPECT_LE(cost("const "), 2 * assigned) << id << ": `a = b` takes " << assigned;
    }
}

// `x` in backticks is a string like another. Only a tagged one (sql`...`) is of a language of its
// own, and only a file with one is searched for them.
TEST(QuerySteps, ATemplateWithoutATagCostsNoSearch) {
    std::string code;
    for (int i = 0; i < 300; ++i) {
        const auto n = std::to_string(i);
        code += "export function f" + n + "(a: number) { return g(a, " + n + ").c; }\n";
    }
    const auto cost = [&](std::string_view last) {
        const auto text = code + std::string(last);
        const ulsp::core::ArenaScope scope;
        std::string words;
        std::string prose;
        return ulsp::test::steps_of([&] {
            const auto facts =
                extract::extract_file_facts(test::language("typescript"), text,
                                            {.registry = &parse::LanguageRegistry::builtin(),
                                             .stop = {},
                                             .scratch = scope.resource(),
                                             .skip = {},
                                             .words = &words,
                                             .prose = &prose});
            EXPECT_TRUE(facts.has_value());
        });
    };
    (void)cost("const s = 'x';\n"); // the first compiles the language's queries
    const auto quoted = cost("const s = 'x';\n");
    const auto untagged = cost("const s = `x`;\n");
    EXPECT_LE(untagged, quoted + quoted / 50) << "with quotes " << quoted << " steps";
}

} // namespace
