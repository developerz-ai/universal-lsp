// What a run of a query costs at the nodes it has nothing to say about, which are most of a tree:
// little more than walking over them. In steps (steps.hpp), against a cursor's walk of the same
// tree; the patched query.c (cmake/patches/query_walk.inc) is what is counted.
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "steps.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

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

TEST(QuerySteps, ANodeThatConcernsNoPatternIsPassedBy) {
    std::string text;
    for (int i = 0; i < 300; ++i) {
        const auto n = std::to_string(i);
        text += "function f" + n + "(a, b) {\n  return g(a, " + n + ") + { b, c: [h(a)] }.c;\n}\n";
    }
    const auto& language = test::language("javascript");
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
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

} // namespace
