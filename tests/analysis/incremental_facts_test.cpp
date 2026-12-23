// An incremental tree-sitter reparse is not guaranteed to equal a fresh parse
// of the same text (CLAUDE.md, preventive rules). This suite
//  1. drives the raw incremental path — ts_tree_edit + a parse over the old
//     tree, none of InteractiveTree's corrections — over random edit scripts
//     in every fixture language, reproduces the divergence, and pins what it
//     looks like: both trees hold an error, and equal trees extract equal facts;
//  2. holds InteractiveTree to the property the index needs: after every edit,
//     what is extracted from its tree is what a fresh parse extracts.
#include "analysis/extract/facts_dump.hpp"
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "fixture_corpus.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;

TSPoint point_at(std::string_view text, std::uint32_t byte) {
    TSPoint p{0, 0};
    std::uint32_t line_start = 0;
    for (std::uint32_t i = 0; i < byte; ++i) {
        if (text[i] == '\n') {
            ++p.row;
            line_start = i + 1;
        }
    }
    p.column = byte - line_start;
    return p;
}

parse::TreeHandle parse_text(const parse::Language& language, std::string_view text,
                             const TSTree* old_tree) {
    return parse::parse({.language = language.ts_language(),
                         .bytes = text,
                         .old_tree = old_tree,
                         .included_ranges = {}},
                        {})
        .value();
}

std::string facts_of(const parse::Language& language, const TSTree* tree, std::string_view text) {
    const ulsp::core::ArenaScope scope;
    const auto facts = extract::extract_from_tree(language, tree, text,
                                                  {.registry = &parse::LanguageRegistry::builtin(),
                                                   .stop = {},
                                                   .scratch = scope.resource(),
                                                   .skip = {}});
    return extract::dump(facts.value(), text);
}

struct Edit {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    std::string replacement;
};

/// What a person or agent does to a file: types a token the file already
/// uses, a bracket or a quote, deletes a few bytes, cuts a line.
Edit random_edit(std::mt19937& rng, std::string_view text) {
    static constexpr std::string_view kTyped[] = {"(",  ")",  "{",  "}",  "[", "]", "\"", "'",
                                                  "\n", " ",  "x",  ";",  ",", ".", ":",  "=",
                                                  "#",  "//", "/*", "*/", "<", ">", "\t", "end\n"};
    const auto size = static_cast<std::uint32_t>(text.size());
    const auto at = std::uniform_int_distribution<std::uint32_t>(0, size)(rng);
    switch (rng() % 4) {
    case 0: // delete a few bytes
        return {at, std::min(size, at + 1 + static_cast<std::uint32_t>(rng() % 8)), {}};
    case 1: { // paste a piece of the file somewhere else
        const auto from = std::uniform_int_distribution<std::uint32_t>(0, size)(rng);
        return {at, at, std::string(text.substr(from, 1 + (rng() % 40)))};
    }
    case 2: { // cut to the end of the line
        const auto eol = text.find('\n', at);
        return {at, eol == std::string_view::npos ? size : static_cast<std::uint32_t>(eol), {}};
    }
    default:
        return {at, at, std::string(kTyped[rng() % std::size(kTyped)])};
    }
}

/// Applies `edit` to `text` and `tree` as an editor's didChange would.
parse::TreeHandle reparse_incrementally(const parse::Language& language, std::string& text,
                                        parse::TreeHandle tree, const Edit& edit) {
    TSInputEdit input{};
    input.start_byte = edit.begin;
    input.old_end_byte = edit.end;
    input.new_end_byte = edit.begin + static_cast<std::uint32_t>(edit.replacement.size());
    input.start_point = point_at(text, edit.begin);
    input.old_end_point = point_at(text, edit.end);
    text.replace(edit.begin, edit.end - edit.begin, edit.replacement);
    input.new_end_point = point_at(text, input.new_end_byte);
    ts_tree_edit(tree.get(), &input);
    return parse_text(language, text, tree.get());
}

const std::vector<std::string> kLanguages{
    "c",   "cpp", "csharp", "elixir", "go",   "java",  "javascript", "kotlin",
    "lua", "php", "python", "ruby",   "rust", "swift", "typescript", "tsx"};

const test::Sample& sample(const std::string& language) {
    static const auto corpus = test::fixture_corpus(ULSP_ANALYSIS_FIXTURES);
    for (const auto& s : corpus) {
        if (s.language == language) {
            return s;
        }
    }
    throw ulsp::core::InvariantError("incremental_facts_test", "no fixture for " + language,
                                     "add tests/analysis/fixtures/" + language);
}

bool has_error(const parse::TreeHandle& tree) {
    return ts_node_has_error(ts_tree_root_node(tree.get()));
}

/// Runs random edit scripts down the raw incremental path and returns how
/// often its tree was not a fresh parse's. Asserts what the product relies on.
std::uint32_t raw_divergences(const std::string& id, std::span<const std::uint32_t> seeds) {
    constexpr int kSteps = 40;
    const auto& language = test::language(id);
    std::uint32_t divergences = 0;
    for (const auto seed : seeds) {
        std::mt19937 rng(seed);
        std::string text = sample(id).source;
        auto tree = parse_text(language, text, nullptr);
        for (int step = 0; step < kSteps; ++step) {
            const auto edit = random_edit(rng, text);
            tree = reparse_incrementally(language, text, std::move(tree), edit);
            auto fresh = parse_text(language, text, nullptr);
            if (parse::trees_equal(ts_tree_root_node(tree.get()), ts_tree_root_node(fresh.get()))) {
                // What the debug cross-check relies on: comparing trees is
                // enough, equal ones never extract different facts. One step
                // in four: extraction is most of what a step costs.
                if (step % 4 == 0) {
                    EXPECT_EQ(facts_of(language, tree.get(), text),
                              facts_of(language, fresh.get(), text))
                        << "seed " << seed << " step " << step << ", equal trees of:\n"
                        << text;
                }
                continue;
            }
            ++divergences;
            // What InteractiveTree relies on: an error-free incremental tree
            // is a fresh parse's tree.
            EXPECT_TRUE(has_error(tree) && has_error(fresh))
                << "seed " << seed << " step " << step
                << ": the trees differ and one has no error. InteractiveTree trusts an "
                   "error-free incremental tree; it must not any more. Text:\n"
                << text;
            tree = std::move(fresh); // the next step starts from the truth
        }
    }
    return divergences;
}

// The reproduction, on the scripts that showed it (C, seeds 2, 3 and 7; 38 of
// 38 400 edits over 60 seeds and 16 languages did, in 13 of the languages).
// Zero would mean the pinned tree-sitter or grammar no longer diverges on
// them: good news, and the moment to revisit what InteractiveTree pays for (a
// full parse per edit of a broken file).
TEST(IncrementalReparse, RawPathDivergesFromAFreshParse) {
    constexpr std::array<std::uint32_t, 3> kSeeds{2, 3, 7};
    EXPECT_GT(raw_divergences("c", kSeeds), 0U)
        << "no incremental reparse differed from a fresh parse";
}

class IncrementalFacts : public ::testing::TestWithParam<std::string> {};

// Wherever the raw path diverges, both trees hold an error; where it does not,
// the facts are the same. Per language, so a grammar that breaks it is named.
TEST_P(IncrementalFacts, RawPathDivergesOnlyBetweenTwoErrorRecoveries) {
    constexpr std::array<std::uint32_t, 4> kSeeds{1, 2, 3, 4};
    RecordProperty("divergences", static_cast<int>(raw_divergences(GetParam(), kSeeds)));
}

TEST_P(IncrementalFacts, EveryEditExtractsWhatAFreshParseDoes) {
    const auto& language = test::language(GetParam());
    const auto& source = sample(GetParam()).source;
    const auto of_source = facts_of(language, parse_text(language, source, nullptr).get(), source);
    std::uint32_t incremental = 0;
    for (std::uint32_t seed = 1; seed <= 3; ++seed) {
        SCOPED_TRACE("seed " + std::to_string(seed));
        std::mt19937 rng(seed);
        // A cadence longer than the script: no periodic full reparse helps.
        auto doc = parse::InteractiveTree::open(language.ts_language(), source, {}, 1000).value();
        for (int step = 0; step < 40; ++step) {
            // One edit in three breaks the text as it likes, the next puts
            // the sample back, the third adds a blank line to it: both the
            // error path and the incremental one run.
            Edit edit;
            if (step % 3 == 0) {
                edit = random_edit(rng, doc.text());
            } else if (step % 3 == 1) {
                edit = {0, static_cast<std::uint32_t>(doc.text().size()), source};
            } else {
                const auto from =
                    std::uniform_int_distribution<std::size_t>(0, doc.text().size())(rng);
                const auto eol = doc.text().find('\n', from);
                const auto at =
                    static_cast<std::uint32_t>(eol == std::string_view::npos ? 0 : eol + 1);
                edit = {at, at, "\n"};
            }
            const auto kind = doc.apply(
                {.begin = edit.begin, .end = edit.end, .replacement = edit.replacement}, {});
            ASSERT_TRUE(kind.has_value());
            incremental += kind.value() == parse::ReparseKind::incremental ? 1U : 0U;
            const auto fresh = parse_text(language, doc.text(), nullptr);
            // A full reparse is a fresh parse itself, so its facts are asked for one step in
            // four; what came off the incremental path is asked for every time.
            if (kind.value() == parse::ReparseKind::incremental || step % 4 == 0 ||
                !parse::trees_equal(ts_tree_root_node(doc.tree()),
                                    ts_tree_root_node(fresh.get()))) {
                ASSERT_EQ(facts_of(language, doc.tree(), doc.text()),
                          doc.text() == source ? of_source
                                               : facts_of(language, fresh.get(), doc.text()))
                    << "step " << step << " of:\n"
                    << doc.text();
            }
        }
        EXPECT_EQ(doc.divergences(), 0U); // debug builds: the cross-check never stepped in
    }
    EXPECT_GT(incremental, 0U) << "every reparse was full: the incremental path did not run";
}

// However a tree drifted, a save — and every Nth edit — leaves exactly what a
// fresh parse gives.
TEST_P(IncrementalFacts, FullReparseCadenceAndSaveRestoreAFreshTree) {
    const auto& language = test::language(GetParam());
    constexpr std::uint32_t kEvery = 7;
    std::mt19937 rng(1);
    auto doc =
        parse::InteractiveTree::open(language.ts_language(), sample(GetParam()).source, {}, kEvery)
            .value();
    for (std::uint32_t step = 1; step <= 3 * kEvery; ++step) {
        const auto edit = random_edit(rng, doc.text());
        const auto kind =
            doc.apply({.begin = edit.begin, .end = edit.end, .replacement = edit.replacement}, {});
        ASSERT_TRUE(kind.has_value());
        if (step % kEvery == 0) {
            EXPECT_EQ(kind.value(), parse::ReparseKind::full);
            EXPECT_EQ(doc.edits_since_full(), 0U);
        }
    }
    ASSERT_EQ(doc.save({}).value(), parse::ReparseKind::full);
    const auto fresh = parse_text(language, doc.text(), nullptr);
    EXPECT_TRUE(parse::trees_equal(ts_tree_root_node(doc.tree()), ts_tree_root_node(fresh.get())));
}

INSTANTIATE_TEST_SUITE_P(Languages, IncrementalFacts, ::testing::ValuesIn(kLanguages),
                         [](const auto& param_info) { return param_info.param; });

} // namespace
