// What the extraction asks of a node costs, asked of every definition and call of a file: a part of
// it by name, and its parent. In steps (steps.hpp).
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "steps.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

parse::TreeHandle parsed(const parse::Language& language, std::string_view text) {
    return parse::parse({.language = language.ts_language(),
                         .bytes = text,
                         .old_tree = nullptr,
                         .included_ranges = {}},
                        {})
        .value();
}

// tree-sitter compares a name with each that the grammar has, from the first.
TEST(NodeSteps, TheLastFieldOfAGrammarIsFoundAsFastAsTheFirst) {
    const auto* grammar = test::language("typescript").ts_language();
    const auto tree = parsed(test::language("typescript"), "a;\n");
    const TSNode leaf = ts_node_descendant_for_byte_range(ts_tree_root_node(tree.get()), 0, 1);
    ASSERT_STREQ(ts_node_type(leaf), "identifier");
    const auto cost = [&](std::uint32_t id) {
        const auto* name = ts_language_field_name_for_id(grammar, static_cast<TSFieldId>(id));
        return ulsp::test::steps_of([&] {
            for (int i = 0; i < 1000; ++i) {
                EXPECT_TRUE(ts_node_is_null(parse::field(leaf, name)));
            }
        });
    };
    const auto last = ts_language_field_count(grammar);
    ASSERT_GT(last, 30U);
    EXPECT_LE(cost(last), 2 * cost(1));
}

// Its wrappers, its doc, its type, its place among its siblings: each reader goes over the
// definitions of a file from the first, and the cursor has to go back for it.
TEST(NodeSteps, AParentIsLookedForOnce) {
    std::string text;
    for (int i = 0; i < 300; ++i) {
        text += "export function f" + std::to_string(i) + "(a: Row) { return g(a, [1, 2]); }\n";
    }
    const auto tree = parsed(test::language("typescript"), text);
    const TSNode root = ts_tree_root_node(tree.get());
    std::vector<TSNode> names;
    for (std::uint32_t i = 0; i < ts_node_named_child_count(root); ++i) {
        const TSNode made = parse::field(ts_node_named_child(root, i), "declaration");
        names.push_back(parse::field(made, "name"));
    }
    ASSERT_EQ(names.size(), 300U);
    const parse::ParentCache parents;
    const auto pass = [&] {
        return ulsp::test::steps_of([&] {
            for (const TSNode name : names) {
                EXPECT_STREQ(ts_node_type(parse::parent_of(name)), "function_declaration");
            }
        });
    };
    const auto first = pass();
    const auto second = pass();
    EXPECT_LE(second, first / 2) << "the first pass takes " << first << " steps";
}

} // namespace
