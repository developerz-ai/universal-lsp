// What the index knows of a file's comments and strings (analysis/extract/prose.hpp) says of a
// place in one what the file's tree says: a scan that asks it parses nothing for that place.
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/arena.hpp"
#include "engine/index/read_places.hpp"
#include "index/name_syntax.hpp"
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

constexpr const char* samples = ULSP_PLUGIN_SAMPLES;

struct Extraction {
    analysis::extract::FileFacts facts;
    std::string prose;
};

Extraction extraction_of(const analysis::parse::Language& language, std::string_view text) {
    const core::ArenaScope scope;
    Extraction out;
    auto facts = analysis::extract::extract_file_facts(
        language, text,
        {.registry = &analysis::parse::LanguageRegistry::builtin(),
         .stop = {},
         .scratch = scope.resource(),
         .skip = {},
         .prose = &out.prose});
    EXPECT_TRUE(facts.has_value());
    out.facts = std::move(facts.value());
    return out;
}

/// `visit(begin, end)` for every word of `text`.
template <class Visit>
void each_word(std::string_view text, const Visit& visit) {
    for (std::uint32_t i = 0; i < text.size(); ++i) {
        const std::uint32_t begin = i;
        while (i < text.size() && indexer::name_byte(text[i])) {
            ++i;
        }
        if (i != begin) {
            visit(begin, i);
        }
    }
}

/// Every sample of a plugin.
class NameProse : public testing::TestWithParam<std::string> {};

TEST_P(NameProse, SaysOfAPlaceWhatTheTreeSays) {
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    std::size_t told = 0;
    bool programs = false; // of a page alone the index says nothing
    for (const auto& entry : fs::recursive_directory_iterator(fs::path(samples) / GetParam())) {
        const auto path = entry.path().string();
        if (!entry.is_regular_file() || path.ends_with(".golden")) {
            continue;
        }
        const std::string text = slurp(entry.path());
        const auto* language = registry.detect(path, text);
        if (language == nullptr) {
            continue;
        }
        programs |= !analysis::extract::is_page(language->id()) || language->id() == "php";
        const auto [facts, prose] = extraction_of(*language, text);
        const auto content = core::hash128(text);
        indexer::ReadPlaces by_index;
        indexer::ReadPlaces by_tree;
        indexer::NameSyntax index(by_index, path, *language, registry, text, content, facts, {},
                                  analysis::extract::ProseMap(prose));
        indexer::NameSyntax tree(by_tree, path, *language, registry, text, content, facts, {});
        each_word(text, [&](std::uint32_t begin, std::uint32_t end) {
            const auto by_index_alone = index.told(begin, end);
            if (!by_index_alone) {
                return;
            }
            ++told;
            const auto& got = *by_index_alone;
            const auto want = tree.at(begin, end);
            EXPECT_TRUE(got.kind == want.kind && got.receiver == want.receiver &&
                        got.shorthand == want.shorthand && got.pattern == want.pattern &&
                        got.declared == want.declared && got.loaded == want.loaded &&
                        got.language == want.language)
                << path << ": '" << std::string_view(text).substr(begin, end - begin)
                << "' at byte " << begin << " is of kind " << static_cast<int>(got.kind)
                << " by the index, " << static_cast<int>(want.kind) << " by the tree";
            if (language->id() == "php") {
                EXPECT_EQ(index.in_page(begin, end), tree.in_page(begin, end)) << path << begin;
            }
        });
    }
    EXPECT_EQ(told > 0, programs) << told << " places told";
}

std::vector<std::string> languages() {
    std::vector<std::string> out;
    for (const auto& entry : fs::directory_iterator(fs::path(samples))) {
        if (entry.is_directory()) {
            out.push_back(entry.path().filename().string());
        }
    }
    std::ranges::sort(out);
    return out;
}

INSTANTIATE_TEST_SUITE_P(Languages, NameProse, testing::ValuesIn(languages()),
                         [](const auto& test) { return test.param; });

/// The kinds of the places of `word` that are told without a tree, "-" for one that is not.
std::string told_of(std::string_view language_id, std::string_view text, std::string_view word) {
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    const auto& language = *registry.find(language_id);
    const auto [facts, prose] = extraction_of(language, text);
    indexer::ReadPlaces places;
    indexer::NameSyntax syntax(places, "a", language, registry, text, core::hash128(text), facts,
                               {}, analysis::extract::ProseMap(prose));
    std::string out;
    each_word(text, [&](std::uint32_t begin, std::uint32_t end) {
        if (text.substr(begin, end - begin) != word) {
            return;
        }
        const auto place = syntax.told(begin, end);
        if (!place) {
            out += '-';
            return;
        }
        EXPECT_EQ(syntax.at(begin, end).kind, place->kind);
        EXPECT_EQ(places.parses(), 0U) << "it was parsed all the same";
        switch (place->kind) {
        case indexer::NamePlace::Kind::text:
            out += 't';
            break;
        case indexer::NamePlace::Kind::quoted:
            out += 'q';
            break;
        case indexer::NamePlace::Kind::local:
            out += 'l';
            break;
        default:
            out += '?';
        }
    });
    return out;
}

TEST(NameProseOf, CommentsAndStringsAreTold) {
    EXPECT_EQ(told_of("python", "# run it\nrun()\nx = 'to run'\ny = 'run'\n", "run"), "t-tq");
    EXPECT_EQ(told_of("swift", "/// Calls `run`, or run().\nfunc go() { run() }\n", "run"), "qt-");
    EXPECT_EQ(told_of("typescript", "const a = `to run ${run}`; // run\n", "run"), "t-t");
    // PHP's variable is one wherever it stands; a static property is none.
    EXPECT_EQ(told_of("php", "<p>run</p><?php $run = \"$run\"; self::$run; // $run\n", "run"),
              "-ll-t");
}

// An operator between two strings is in neither, and nothing else of the text says that it is not.
TEST(NameProseOf, WhatStandsBetweenTwoStringsIsNoProse) {
    const std::string text = "a = 'one' + 'two'\n";
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    const auto [facts, prose] = extraction_of(*registry.find("ruby"), text);
    indexer::ReadPlaces places;
    indexer::NameSyntax syntax(places, "a", *registry.find("ruby"), registry, text,
                               core::hash128(text), facts, {}, analysis::extract::ProseMap(prose));
    const auto plus = static_cast<std::uint32_t>(text.find('+'));
    EXPECT_FALSE(syntax.told(plus, plus + 1).has_value());
    EXPECT_TRUE(syntax.told(plus + 3, plus + 6).has_value());
}

// A string is code to somebody else in these: whether it is one here, the tree says.
TEST(NameProseOf, WhatAStringMayBeReadForIsNot) {
    EXPECT_EQ(told_of("python", "__all__ = ['run']\n# run\n", "run"), "--");
    EXPECT_EQ(told_of("rust", "fn f() { println!(\"{run}\"); } // run\n", "run"), "-t");
    EXPECT_EQ(told_of("ruby", "%w[run stop] # run\n", "run"), "-t");
    EXPECT_EQ(told_of("javascript", "t('import { liveCounts }'); // liveCounts\n", "liveCounts"),
              "-t");
    EXPECT_EQ(told_of("ruby", "a = <<~JS\n  run() // run\nJS\n# run\n", "run"), "--t");
}

// The words of the language itself are no use of what somebody called the same.
TEST(NameProseOf, AKeywordIsNoWordOfTheCode) {
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    const auto may_have_match = [&](std::string_view text) {
        const core::ArenaScope scope;
        std::string words;
        EXPECT_TRUE(analysis::extract::extract_file_facts(*registry.find("php"), text,
                                                          {.registry = &registry,
                                                           .stop = {},
                                                           .scratch = scope.resource(),
                                                           .skip = {},
                                                           .words = &words})
                        .has_value());
        return analysis::extract::may_have(words, "match");
    };
    EXPECT_FALSE(may_have_match("<?php $a = match (true) { default => 1 };\n"));
    EXPECT_FALSE(may_have_match("<?php function f() { return match (true) { default => 1 }; }\n"));
    EXPECT_TRUE(may_have_match("<?php $a = match (true) { default => $b->match() };\n"));
}

// Every file writes about `hub` and calls it: the call is an edge, and the comment needs no parse.
// Half of what one `explore` of django parsed was for places like that.
TEST_F(NameUses, NothingIsParsedForWhatACommentSays) {
    Files files{{"core.py", "def hub():\n    return 1\n"}};
    for (int i = 0; i < 20; ++i) {
        const auto n = std::to_string(i);
        files.emplace_back("app/m" + n + ".py", "from core import hub\n\n\ndef c" + n +
                                                    "():\n    # Asks the hub, once.\n"
                                                    "    return hub() or 'no hub'\n");
    }
    load(files);
    const auto uses = scan("hub");
    EXPECT_TRUE(uses.none()) << uses.unexplained.size();
    EXPECT_EQ(snap_->read_places().parses(), 0U);

    // What changed since is read as it is now.
    spit(repo() / "app/m7.py", "def c7(x):\n    return x.hub() # hub\n");
    (void)scan("hub");
    EXPECT_GT(snap_->read_places().parses(), 0U);
}

} // namespace
} // namespace ulsp::test
