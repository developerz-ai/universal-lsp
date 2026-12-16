// Golden type dumps: every fixture under tests/analysis/types/fixtures/ is
// inferred and its known-typed sites, each with the provenance chain that
// explains it, must equal `<fixture>.types.txt` beside it. Regenerate with
// `bin/dev golden` and review the diff: each line is a claim about the code.
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::analysis;

bool updating() {
    const char* v = std::getenv(
        "ULSP_UPDATE_GOLDEN"); // NOLINT(concurrency-mt-unsafe): read once, before threads
    return v != nullptr && std::string_view(v) == "1";
}

std::vector<fs::path> fixtures() {
    std::vector<fs::path> out;
    for (const auto& e : fs::recursive_directory_iterator(ULSP_TYPES_FIXTURES)) {
        if (e.is_regular_file() && e.path().extension() != ".txt") { // not a dump
            out.push_back(e.path());
        }
    }
    std::ranges::sort(out);
    return out;
}

/// Every language whose plugin declares type rules.
std::vector<std::string> typed_languages() {
    std::vector<std::string> out;
    for (const auto& language : parse::LanguageRegistry::builtin().languages()) {
        if (types::has_builtin_type_rules(language->id())) {
            out.emplace_back(language->id());
        }
    }
    return out;
}

TEST(TypesGolden, EveryLanguageWithTypeRulesHasAFixture) {
    // The half-typed tests below and fuzz_types start from the fixtures.
    const auto all = fixtures();
    for (const auto& language : typed_languages()) {
        EXPECT_TRUE(std::ranges::any_of(
            all, [&](const auto& path) { return path.parent_path().filename() == language; }))
            << "add a file to " << ULSP_TYPES_FIXTURES << "/" << language
            << ", then `bin/dev golden`";
    }
}

TEST(TypesGolden, EveryFixtureMatchesItsDump) {
    const auto all = fixtures();
    ASSERT_FALSE(all.empty());
    for (const auto& path : all) {
        const auto language = path.parent_path().filename().string();
        const auto text = test::read_file(path.string());
        const auto inferred = test::infer_text(language, text);
        EXPECT_FALSE(inferred.types->exhausted()) << path;
        const auto actual = inferred.types->dump(text);
        const auto golden = path.string() + ".types.txt";
        if (updating()) {
            std::ofstream(golden, std::ios::binary) << actual;
            continue;
        }
        ASSERT_TRUE(fs::exists(golden)) << golden << " missing; generate it with `bin/dev golden`";
        EXPECT_EQ(test::read_file(golden), actual)
            << path << ": inferred types changed. If intended: `bin/dev golden`, review the diff.";
    }
}

// An editor sends what is typed so far: a `def` with no name yet, a class with
// no end. Each word or sign of a fixture is taken out in turn, then the rest of
// its line (`def` before a line `@store = x` is `def @store`), then all after it.
// A fixture's words are dealt out to kHands tests: one alone is seconds of work.
constexpr int kHands = 3;

class TypesHalfTyped : public testing::TestWithParam<std::tuple<std::string, int>> {};

TEST_P(TypesHalfTyped, IsInferredWithoutACrashOrAnExhaustedBudget) {
    const auto word = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    };
    const auto& [language, hand] = GetParam();
    // A few dozen lines that spend it are a constraint tried without end.
    const auto infer = [&id = language](const std::string& text) {
        EXPECT_FALSE(test::infer_text(id, text).types->exhausted()) << text;
    };
    int words = 0;
    for (const auto& path : fixtures()) {
        if (path.parent_path().filename() != language) {
            continue;
        }
        const auto text = test::read_file(path.string());
        for (std::size_t at = 0; at < text.size();) {
            auto end = at + 1;
            while (word(text[at]) && end < text.size() && word(text[end])) {
                ++end;
            }
            if (std::isspace(static_cast<unsigned char>(text[at])) == 0 &&
                words++ % kHands == hand) {
                SCOPED_TRACE(path.string() + " without byte " + std::to_string(at));
                infer(text.substr(0, at) + text.substr(end));
                const auto line = std::min(text.find('\n', at), text.size() - 1) + 1;
                infer(text.substr(0, at) + text.substr(line));
                infer(text.substr(0, at));
            }
            at = end;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Fixtures, TypesHalfTyped,
                         testing::Combine(testing::ValuesIn(typed_languages()),
                                          testing::Values(0, 1, 2)),
                         [](const auto& test) {
                             return std::get<0>(test.param) + "_" +
                                    std::to_string(std::get<1>(test.param));
                         });

} // namespace
