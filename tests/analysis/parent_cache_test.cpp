// parse::ParentCache answers ts_node_parent without the walk from the root.
// Property: for every node of a tree — whole or broken, asked about in
// document order, backwards or at random — it is the same answer.
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "fixture_corpus.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

std::vector<TSNode> every_node(TSNode root) {
    std::vector<TSNode> out;
    parse::TreeCursor cursor(root);
    for (;;) {
        out.push_back(cursor.node());
        if (ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return out;
            }
        }
    }
}

void expect_parents(const std::vector<TSNode>& nodes) {
    parse::ParentCache cache;
    for (const bool again : {false, true}) { // looked for, then remembered
        for (const TSNode node : nodes) {
            const TSNode expected = ts_node_parent(node);
            // Through the seam the extractor uses, and so through the cache.
            ASSERT_TRUE(ts_node_eq(parse::parent_of(node), expected))
                << ts_node_type(node) << " at " << ts_node_start_byte(node) << "-"
                << ts_node_end_byte(node) << (again ? ", asked again" : "");
        }
    }
}

void expect_parents_without_a_cache(const std::vector<TSNode>& nodes) {
    for (const TSNode node : nodes) {
        ASSERT_TRUE(ts_node_eq(parse::parent_of(node), ts_node_parent(node)))
            << ts_node_type(node) << " at " << ts_node_start_byte(node);
    }
}

void expect_same_parents(const parse::Language& language, std::string_view text,
                         std::uint32_t seed) {
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    auto nodes = every_node(ts_tree_root_node(tree.get()));
    expect_parents_without_a_cache(nodes);
    expect_parents(nodes); // document order: what finalize() does
    std::ranges::reverse(nodes);
    expect_parents(nodes);
    std::mt19937 rng(seed);
    std::ranges::shuffle(nodes, rng);
    expect_parents(nodes);
    // A node, then its ancestors to the root: `for (up = parent_of(up); ...)`.
    parse::ParentCache cache;
    for (std::size_t i = 0; i < nodes.size(); i += 7) {
        for (TSNode up = nodes[i]; !ts_node_is_null(up);) {
            const TSNode expected = ts_node_parent(up);
            ASSERT_TRUE(ts_node_eq(parse::parent_of(up), expected));
            up = expected;
        }
    }
}

TEST(ParentCache, AnswersWhatTsNodeParentAnswers) {
    for (const auto& sample : test::fixture_corpus(ULSP_ANALYSIS_FIXTURES)) {
        SCOPED_TRACE("language " + sample.language);
        const auto& language = test::language(sample.language);
        expect_same_parents(language, sample.source, 1);
        // Broken text: ERROR and zero-width MISSING nodes, spans that touch.
        for (std::uint32_t seed = 1; seed <= 6; ++seed) {
            std::mt19937 rng(seed);
            std::string text = sample.source;
            for (int i = 0; i < 8; ++i) {
                const auto at = std::uniform_int_distribution<std::size_t>(0, text.size() - 1)(rng);
                constexpr std::string_view kBytes = "(){}[]\"';,\n";
                if ((rng() & 1U) != 0) {
                    text.insert(at, 1, kBytes[rng() % kBytes.size()]);
                } else {
                    text.erase(at, 1 + (rng() % 12));
                }
            }
            expect_same_parents(language, text, seed);
            if (::testing::Test::HasFatalFailure()) {
                return;
            }
        }
    }
}

TEST(ParentCache, WithoutOneParentOfIsTsNodeParent) {
    const auto tree = parse::parse({.language = test::language("javascript").ts_language(),
                                    .bytes = "let a = 1;\n",
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const TSNode root = ts_tree_root_node(tree.get());
    EXPECT_TRUE(ts_node_is_null(parse::parent_of(root)));
    EXPECT_TRUE(ts_node_eq(parse::parent_of(ts_node_child(root, 0)), root));
}

// Above the root is nothing, and nothing is above that: who asks for the parent of a parent need
// not look between the two, however broken the text is.
TEST(ParentCache, NothingHasNoParent) {
    EXPECT_TRUE(ts_node_is_null(parse::parent_of(TSNode{})));
    const parse::ParentCache cache;
    EXPECT_TRUE(ts_node_is_null(parse::parent_of(TSNode{})));
}

// Found by fuzz_extract: `{.u` in a file so broken that nothing is around the list it is in.
TEST(ParentCache, ADesignatorAtTheTopOfABrokenFileIsRead) {
    for (const std::string_view text : {"{A{{<@K{.u\x01{\xff=?\xd5"
                                        "f<le.{p{",
                                        ".u{.=", "{.a"}) {
        for (const std::string_view language : {"cpp", "c"}) {
            EXPECT_TRUE(test::extract(language, text).defs.range.empty())
                << language << ' ' << text;
        }
    }
}

TEST(ParentCache, OnePerThread) {
    const parse::ParentCache first;
    EXPECT_THROW(const parse::ParentCache second, ulsp::core::InvariantError);
}

} // namespace
