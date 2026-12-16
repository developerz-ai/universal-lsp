// parse::ParentCache answers ts_node_parent without the walk from the root.
// Property: for every node of a tree — whole or broken, asked about in
// document order, backwards or at random — it is the same answer.
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "fixture_corpus.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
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
    for (const TSNode node : nodes) {
        const TSNode expected = ts_node_parent(node);
        // Through the seam the extractor uses, and so through the cache.
        ASSERT_TRUE(ts_node_eq(parse::parent_of(node), expected))
            << ts_node_type(node) << " at " << ts_node_start_byte(node) << "-"
            << ts_node_end_byte(node);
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

TEST(ParentCache, OnePerThread) {
    const parse::ParentCache first;
    EXPECT_THROW(const parse::ParentCache second, ulsp::core::InvariantError);
}

// --- Regression guard: quadratic parent lookup on a deep file ---
// A from-the-root walk for each node is quadratic; the cache must keep the
// work linear. Verify correctness on a sample, because ts_node_parent itself
// is O(depth) here and calling it for all 20k nodes restores that cost.
TEST(ParentCache, QuadraticParentLookupScaling) {
    std::string text;
    text.reserve(20000 * 12);
    for (int i = 0; i < 20000; ++i) {
        text += "if (true) ";
    }
    text += "let end = 0;\n";

    const auto tree = parse::parse({.language = test::language("javascript").ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    parse::ParentCache cache;
    const auto nodes = every_node(ts_tree_root_node(tree.get()));
    ASSERT_GT(nodes.size(), 10000U);
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const TSNode parent = parse::parent_of(nodes[i]);
        if (i % 1000 == 0) {
            ASSERT_TRUE(ts_node_eq(parent, ts_node_parent(nodes[i])))
                << ts_node_type(nodes[i]) << " at " << ts_node_start_byte(nodes[i]);
        }
        EXPECT_LE(cache.chain_depth(), cache.max_depth());
    }
    EXPECT_LT(cache.total_steps(), nodes.size() * 64)
        << "parent lookup degraded to O(depth) per node";
}

// --- Regression guard: bounded chain handling ---
// A traversal that would run past the bound must fall back to ts_node_parent
// and still return the true parent; a tighter bound forces that path.
TEST(ParentCache, BoundedChainHandling) {
    std::string text;
    for (int i = 0; i < 256; ++i) {
        text += "function f" + std::to_string(i) + "() {\n";
    }
    text += "return 1;\n";
    for (int i = 0; i < 256; ++i) {
        text += "}\n";
    }

    const auto tree = parse::parse({.language = test::language("javascript").ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    parse::ParentCache cache;
    const auto nodes = every_node(ts_tree_root_node(tree.get()));
    for (const TSNode node : nodes) {
        ASSERT_TRUE(ts_node_eq(parse::parent_of(node), ts_node_parent(node)))
            << "depth " << cache.chain_depth();
    }
    const auto bound = cache.max_depth();
    EXPECT_GT(bound, 0U);
    EXPECT_LE(bound, parse::kDefaultMaxChainDepth);
    for (const TSNode node : nodes) {
        (void)parse::parent_of(node);
        EXPECT_LE(cache.chain_depth(), bound);
    }

    cache.set_max_depth(4);
    for (const TSNode node : nodes) {
        ASSERT_TRUE(ts_node_eq(parse::parent_of(node), ts_node_parent(node)))
            << "with bounded chain depth 4";
        EXPECT_LE(cache.chain_depth(), 4U);
    }
}

// --- Regression guard: incremental reparse divergence and recovery ---
TEST(ParentCache, IncrementalReparseDivergence) {
    const auto& language = test::language("javascript");
    std::string text = "let a = 1;\nlet b = 2;\n";
    const auto full_tree = parse::parse({.language = language.ts_language(),
                                         .bytes = text,
                                         .old_tree = nullptr,
                                         .included_ranges = {}},
                                        {})
                               .value();

    parse::ParentCache cache;
    cache.reset_on_full_parse(full_tree.get());
    cache.set_incremental(true);
    for (const TSNode node : every_node(ts_tree_root_node(full_tree.get()))) {
        (void)parse::parent_of(node);
    }
    EXPECT_FALSE(cache.has_diverged()) << "identical tree must not diverge";

    std::string changed = "let a = 1; let b = foo(bar\n";
    const auto inc_tree = parse::parse({.language = language.ts_language(),
                                        .bytes = changed,
                                        .old_tree = full_tree.get(),
                                        .included_ranges = {}},
                                       {})
                              .value();
    for (const TSNode node : every_node(ts_tree_root_node(inc_tree.get()))) {
        (void)parse::parent_of(node);
    }
    EXPECT_TRUE(cache.has_diverged()) << "changed tree must be flagged as divergent";

    const auto reparse = parse::parse({.language = language.ts_language(),
                                       .bytes = changed,
                                       .old_tree = nullptr,
                                       .included_ranges = {}},
                                      {})
                             .value();
    cache.reset_on_full_parse(reparse.get());
    EXPECT_FALSE(cache.has_diverged());
    for (const TSNode node : every_node(ts_tree_root_node(reparse.get()))) {
        ASSERT_TRUE(ts_node_eq(parse::parent_of(node), ts_node_parent(node)))
            << "after recovery at " << ts_node_start_byte(node);
    }
}

} // namespace
