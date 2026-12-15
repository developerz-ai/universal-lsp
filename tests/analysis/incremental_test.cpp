// Property: after any edit script, the document's tree equals a fresh parse of
// the same text — and the debug-build cross-check never had to step in. Plus
// the full-reparse cadence, the reparse of a tree with an error, and edit
// validation. incremental_facts_test holds the same for every language.
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <array>
#include <random>
#include <string>

namespace {

using namespace ulsp::analysis;
using parse::InteractiveTree;
using parse::ReparseKind;

constexpr std::string_view kStart = "export class Box {\n"
                                    "  constructor(v) { this.v = v; }\n"
                                    "  get() { return this.v; }\n"
                                    "}\n"
                                    "function use(b) {\n"
                                    "  return b.get() + 1;\n"
                                    "}\n";

// Fragments a person or agent types: whole tokens, brackets, statements.
constexpr std::array<std::string_view, 12> kSnippets{
    "x",       " + 2",      ";\n",          "{", "}", "(", ")", "function f() {}\n",
    "\"str\"", "// note\n", "let y = 3;\n", "\n"};

void expect_matches_fresh(const InteractiveTree& doc, const TSLanguage* language) {
    auto fresh = parse::parse(
        {.language = language, .bytes = doc.text(), .old_tree = nullptr, .included_ranges = {}},
        {});
    ASSERT_TRUE(fresh.has_value());
    EXPECT_TRUE(
        parse::trees_equal(ts_tree_root_node(doc.tree()), ts_tree_root_node(fresh.value().get())))
        << "incremental tree differs from a fresh parse of:\n"
        << doc.text();
}

TEST(Incremental, RandomEditScriptsMatchAFreshParse) {
    const auto* language = test::language("javascript").ts_language();
    int incremental = 0;
    for (std::uint32_t seed = 1; seed <= 20; ++seed) {
        SCOPED_TRACE("seed " + std::to_string(seed));
        std::mt19937 rng(seed);
        // A cadence longer than the script: every reparse here is incremental.
        auto doc = InteractiveTree::open(language, std::string(kStart), {}, 1000).value();
        for (int step = 0; step < 60; ++step) {
            const auto size = static_cast<std::uint32_t>(doc.text().size());
            std::uniform_int_distribution<std::uint32_t> at(0, size);
            const auto begin = at(rng);
            const auto span = std::min<std::uint32_t>(
                size - begin, std::uniform_int_distribution<std::uint32_t>(0, 6)(rng));
            const bool insert = (rng() % 3) != 0;
            const auto replacement =
                insert ? kSnippets.at(rng() % kSnippets.size()) : std::string_view{};
            const auto kind = doc.apply(
                {.begin = begin, .end = insert ? begin : begin + span, .replacement = replacement},
                {});
            ASSERT_TRUE(kind.has_value());
            // Only an error-free tree is taken from the incremental path.
            EXPECT_EQ(kind.value() == ReparseKind::incremental,
                      !ts_node_has_error(ts_tree_root_node(doc.tree())));
            incremental += kind.value() == ReparseKind::incremental ? 1 : 0;
        }
        expect_matches_fresh(doc, language);
        EXPECT_EQ(doc.divergences(), 0U);
    }
    EXPECT_GT(incremental, 0) << "no script kept the text parseable: nothing incremental ran";
}

TEST(Incremental, ATreeWithAnErrorIsParsedFromTheTextAlone) {
    const auto* language = test::language("javascript").ts_language();
    auto doc = InteractiveTree::open(language, "let a = 1;\n", {}, 1000).value();
    // Breaks the text: the tree would carry an ERROR, so it is not incremental.
    EXPECT_EQ(doc.apply({.begin = 0, .end = 0, .replacement = "function ( {\n"}, {}).value(),
              ReparseKind::full);
    EXPECT_TRUE(ts_node_has_error(ts_tree_root_node(doc.tree())));
    EXPECT_EQ(doc.edits_since_full(), 0U);
    // Mends it: error-free again, and incremental.
    EXPECT_EQ(doc.apply({.begin = 0, .end = 13, .replacement = ""}, {}).value(),
              ReparseKind::incremental);
    EXPECT_EQ(doc.text(), "let a = 1;\n");
    expect_matches_fresh(doc, language);
}

TEST(Incremental, FullReparseEveryNEditsAndOnSave) {
    const auto* language = test::language("javascript").ts_language();
    auto doc = InteractiveTree::open(language, "let a = 1;\n", {}, 3).value();
    EXPECT_EQ(doc.apply({.begin = 0, .end = 0, .replacement = "\n"}, {}).value(),
              ReparseKind::incremental);
    EXPECT_EQ(doc.apply({.begin = 0, .end = 0, .replacement = "\n"}, {}).value(),
              ReparseKind::incremental);
    EXPECT_EQ(doc.apply({.begin = 0, .end = 0, .replacement = "\n"}, {}).value(),
              ReparseKind::full);
    EXPECT_EQ(doc.edits_since_full(), 0U);
    EXPECT_EQ(doc.apply({.begin = 0, .end = 1, .replacement = ""}, {}).value(),
              ReparseKind::incremental);
    EXPECT_EQ(doc.save({}).value(), ReparseKind::full);
    EXPECT_EQ(doc.text(), "\n\nlet a = 1;\n");
    expect_matches_fresh(doc, language);
}

TEST(Incremental, CancelledReparseForcesTheNextOneFull) {
    const auto* language = test::language("javascript").ts_language();
    auto doc = InteractiveTree::open(language, "let a = 1;\n", {}, 50).value();
    std::stop_source stop;
    stop.request_stop();
    const auto cancelled =
        doc.apply({.begin = 0, .end = 0, .replacement = "let b = 2;\n"}, stop.get_token());
    ASSERT_FALSE(cancelled.has_value());
    EXPECT_EQ(cancelled.error().code(), ulsp::core::ErrorCode::cancelled);
    EXPECT_EQ(doc.apply({.begin = 0, .end = 0, .replacement = "\n"}, {}).value(),
              ReparseKind::full);
    expect_matches_fresh(doc, language);
}

TEST(Incremental, EditOutsideTheTextIsAnInvariantError) {
    auto doc = InteractiveTree::open(test::language("javascript").ts_language(), "abc", {}).value();
    EXPECT_THROW((void)doc.apply({.begin = 2, .end = 9, .replacement = ""}, {}),
                 ulsp::core::InvariantError);
    EXPECT_THROW((void)doc.apply({.begin = 2, .end = 1, .replacement = ""}, {}),
                 ulsp::core::InvariantError);
}

TEST(Incremental, CopiedTreeIsIndependent) {
    auto doc = InteractiveTree::open(test::language("javascript").ts_language(), "let a = 1;\n", {})
                   .value();
    const auto copy = doc.copy_tree();
    ASSERT_NE(copy, nullptr);
    EXPECT_TRUE(parse::trees_equal(ts_tree_root_node(copy.get()), ts_tree_root_node(doc.tree())));
    (void)doc.apply({.begin = 0, .end = 0, .replacement = "let z = 0;\n"}, {});
    EXPECT_FALSE(parse::trees_equal(ts_tree_root_node(copy.get()), ts_tree_root_node(doc.tree())));
}

} // namespace
