// Property: for every compiled-in language(), extraction of hostile input —
// malformed, not UTF-8, CRLF, astral-plane, large, truncated, mutated — never
// crashes and ends in the time a file may take, with well-formed FileFacts:
// every range inside the text, every string inside the table, valid UTF-8 from
// valid UTF-8, every row index backwards or absent. It says the same on every
// system; what the stack decides is robustness_test.cpp's.
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/time_limit.hpp"
#include "hostile_text.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <random>
#include <stop_token>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using test::builtin_ids;
using test::expect_survives;
using test::kParseAnything;
using test::repeated;

class HostileText : public test::EachLanguage {};

INSTANTIATE_TEST_SUITE_P(Languages, HostileText, ::testing::ValuesIn(builtin_ids()),
                         [](const auto& param_info) { return param_info.param; });

TEST(HostileTextCorpus, EveryFixtureLanguageIsCompiledIn) {
    // The corpus must not shrink to nothing because a directory was renamed.
    EXPECT_GE(test::samples().size(), 16U);
}

TEST_P(HostileText, EmptyAndNearEmptyText) {
    {
        for (const std::string_view text : {"",
                                            "\n",
                                            "\r",
                                            "\r\n",
                                            " ",
                                            "\t",
                                            "\xEF\xBB\xBF",
                                            "\xEF\xBB\xBF\n",
                                            "x",
                                            "\"",
                                            "'",
                                            "(",
                                            ")",
                                            "{",
                                            "}",
                                            "<",
                                            "\\",
                                            "/*",
                                            "#",
                                            "@",
                                            "`"}) {
            SCOPED_TRACE("text '" + std::string(text) + "'");
            expect_survives(language(), text);
        }
    }
}

TEST_P(HostileText, BytesThatAreNotUtf8) {
    {
        // Lone continuation, truncated 4-byte lead, overlong NUL, a UTF-16
        // surrogate encoded as UTF-8, bytes no encoding has, Latin-1 text.
        for (const std::string_view bad :
             {"\x80", "\xF0\x9F", "\xC0\x80", "\xED\xA0\x80", "\xFF\xFE\xFD", "caf\xE9"}) {
            SCOPED_TRACE("bytes of length " + std::to_string(bad.size()));
            expect_survives(language(), bad);
            // Inside a file that is otherwise the language: after a third of
            // it, and at its very end.
            std::string text(sample());
            text.insert(text.size() / 3, bad);
            expect_survives(language(), text);
            expect_survives(language(), std::string(sample()) + std::string(bad));
        }
        // A UTF-16 file read as bytes: NUL in the first block means binary,
        // and the default policy does not parse it.
        std::string utf16;
        for (const char c : sample().substr(0, 400)) {
            utf16 += c;
            utf16 += '\0';
        }
        const ulsp::core::ArenaScope scope;
        const auto facts = extract::extract_file_facts(
            language(), utf16,
            {.registry = nullptr, .stop = {}, .scratch = scope.resource(), .skip = {}});
        ASSERT_TRUE(facts.has_value());
        EXPECT_TRUE(facts.value().unparsed);
        EXPECT_EQ(facts.value().skip, extract::SkipReason::binary);
    }
}

TEST_P(HostileText, AstralPlaneCharactersAnywhere) {
    {
        // U+1F600 and U+1D4B3 (a letter: legal in an identifier where the
        // language allows Unicode ones), four bytes each.
        expect_survives(language(), "x\xF0\x9D\x92\xB3 = \"\xF0\x9F\x98\x80\"\n");
        for (std::uint32_t seed = 1; seed <= 8; ++seed) {
            SCOPED_TRACE("seed " + std::to_string(seed));
            std::mt19937 rng(seed);
            std::string text(sample());
            for (int i = 0; i < 24; ++i) {
                auto at = std::uniform_int_distribution<std::size_t>(0, text.size())(rng);
                // Between two characters, never inside one.
                while (at < text.size() &&
                       (static_cast<unsigned char>(text[at]) & 0xC0U) == 0x80U) {
                    ++at;
                }
                text.insert(at, (rng() & 1U) != 0 ? "\xF0\x9F\x98\x80" : "\xF0\x9D\x92\xB3");
            }
            // The text is still valid UTF-8, so every name cut out of it must
            // be valid too.
            ASSERT_TRUE(test::valid_utf8(text));
            expect_survives(language(), text);
        }
    }
}

TEST_P(HostileText, CrlfLineEndings) {
    {
        std::string crlf;
        for (const char c : sample()) {
            if (c == '\n') {
                crlf += '\r';
            }
            crlf += c;
        }
        expect_survives(language(), crlf);
        // Old Mac line endings, and a file that mixes all three.
        std::string cr(sample());
        std::ranges::replace(cr, '\n', '\r');
        expect_survives(language(), cr);
        expect_survives(language(), crlf + std::string(sample()) + cr);
    }
}

// The file that found it: C++ recovers from 20 000 unclosed `function f() {`
// with one ERROR node of 40 000 children, and asking tree-sitter for the
// parent of each definition under it was 20 000 walks along them: minutes.
// Parsed first, so the budget is the extractor's alone, and it has to finish:
// a parse cut short by it would never reach the parents. Linear extraction takes
// about 1 s of this thread's processor time in a dev build and 7 s under ASan.
TEST(HostileTextCorpus, AWideErrorNodeDoesNotCostAWalkPerDefinition) {
    const auto text = repeated("function f() {", 20'000);
    const auto& language = test::language("cpp");
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    parse::TimeLimit limit(std::chrono::seconds{30});
    const ulsp::core::ArenaScope scope;
    const auto facts = extract::extract_from_tree(
        language, tree.get(), text,
        {.registry = nullptr, .stop = {}, .scratch = scope.resource(), .skip = kParseAnything});
    ASSERT_TRUE(facts.has_value() && !limit.over()) << "extraction from the tree took over 30 s";
    EXPECT_GT(facts.value().defs.size(), 1'000U) << "no definitions: no parent was asked for";
    test::expect_well_formed(facts.value(), text);
}

// Whether a doc is the file's licence depends on what is above it: found once, not looked for
// from the top of the file again for each definition. Parsed first, as above.
TEST(HostileTextCorpus, ABlankStartDoesNotCostAScanPerDefinition) {
    const auto text = std::string(600'000, '\n') + repeated("// says f\nint f();\n", 20'000);
    const auto& language = test::language("c");
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    parse::TimeLimit limit(std::chrono::seconds{30});
    const ulsp::core::ArenaScope scope;
    const auto facts = extract::extract_from_tree(
        language, tree.get(), text,
        {.registry = nullptr, .stop = {}, .scratch = scope.resource(), .skip = kParseAnything});
    ASSERT_TRUE(facts.has_value() && !limit.over()) << "extraction from the tree took over 30 s";
    ASSERT_EQ(facts.value().defs.size(), 20'000U);
    EXPECT_FALSE(facts.value().defs.doc[19'999].empty()) << "no doc: nothing was looked for";
}

TEST_P(HostileText, LargeFile) {
    {
        // Past the default limit the file is not parsed at all ...
        const auto big = repeated(sample(), ((std::size_t{4} << 20) / sample().size()) + 1);
        const ulsp::core::ArenaScope scope;
        const auto skipped = extract::extract_file_facts(
            language(), big,
            {.registry = nullptr, .stop = {}, .scratch = scope.resource(), .skip = {}});
        ASSERT_TRUE(skipped.has_value());
        EXPECT_EQ(skipped.value().skip, extract::SkipReason::too_large);
    }
    // ... and under it, a file of some size extracts like any other, on both sides of the
    // byte 65 536: a word that long is one token, where 64 KiB of code are seconds of parsing.
    {
        const auto part = repeated(sample(), ((std::size_t{1} << 13) / sample().size()) + 1);
        expect_survives(language(), part + std::string(std::size_t{1} << 16, 'a') + "\n" + part);
    }
}

TEST_P(HostileText, TruncatedAnywhere) {
    {
        constexpr std::size_t kCuts = 48;
        for (std::size_t cut = 1; cut <= kCuts; ++cut) {
            SCOPED_TRACE("cut " + std::to_string(cut) + "/" + std::to_string(kCuts));
            expect_survives(language(), sample().substr(0, sample().size() * cut / kCuts));
            expect_survives(language(), sample().substr(sample().size() * cut / (kCuts + 1)));
        }
    }
}

TEST_P(HostileText, RandomByteMutations) {
    using namespace std::string_view_literals; // the NUL is one of the bytes
    constexpr auto kBytes = "(){}[]<>\"'`\\/*#;:,.=\n\r\t \0\xFF\x80\xF0"sv;
    {
        for (std::uint32_t seed = 1; seed <= 40; ++seed) {
            SCOPED_TRACE("seed " + std::to_string(seed));
            std::mt19937 rng(seed);
            std::string text(sample());
            for (int i = 0; i < 12 && !text.empty(); ++i) {
                const auto at = std::uniform_int_distribution<std::size_t>(0, text.size() - 1)(rng);
                const char byte = kBytes[rng() % kBytes.size()];
                switch (rng() % 3) {
                case 0:
                    text[at] = byte;
                    break;
                case 1:
                    text.insert(at, 1, byte);
                    break;
                default:
                    text.erase(at, 1 + (rng() % 16));
                    break;
                }
            }
            expect_survives(language(), text);
            if (extract::classify(text) != extract::SkipReason::none) {
                expect_survives(language(), text, {}); // as the index sees it: not parsed
            }
        }
    }
}

TEST_P(HostileText, AStopRequestedBeforehandIsCancelledNotExtracted) {
    {
        {
            std::stop_source stop;
            stop.request_stop();
            const ulsp::core::ArenaScope scope;
            const auto facts = extract::extract_file_facts(language(), sample(),
                                                           {.registry = nullptr,
                                                            .stop = stop.get_token(),
                                                            .scratch = scope.resource(),
                                                            .skip = {}});
            ASSERT_FALSE(facts.has_value());
            EXPECT_EQ(facts.error().code(), ulsp::core::ErrorCode::cancelled);
        }
        // The thread's parser and cursor are fit for the next file.
        expect_survives(language(), sample());
    }
}

} // namespace
