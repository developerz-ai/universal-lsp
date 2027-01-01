// Golden FileFacts: every fixture under tests/analysis/fixtures/<language>/ is
// extracted and dumped (extract/facts_dump) and compared with
// `<fixture>.facts.txt` beside it. An intended change is accepted by
// regenerating — `bin/dev golden` (ULSP_UPDATE_GOLDEN=1) — and reviewing the
// diff in the PR; the test never rewrites a golden on its own.
#include "analysis/extract/facts_dump.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::analysis::test::extract;
using ulsp::analysis::test::read_file;

constexpr std::string_view kGoldenSuffix = ".facts.txt";

bool updating() {
    const char* v = std::getenv(
        "ULSP_UPDATE_GOLDEN"); // NOLINT(concurrency-mt-unsafe): read once, before threads
    return v != nullptr && std::string_view(v) == "1";
}

std::vector<fs::path> fixtures(const fs::path& dir) {
    std::vector<fs::path> out;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.is_regular_file() && !entry.path().string().ends_with(kGoldenSuffix)) {
            out.push_back(entry.path());
        }
    }
    std::ranges::sort(out);
    return out;
}

class GoldenTest : public ::testing::TestWithParam<std::string> {};

TEST_P(GoldenTest, MatchesFactsDump) {
    const fs::path dir = fs::path(ULSP_ANALYSIS_FIXTURES) / GetParam();
    const auto files = fixtures(dir);
    ASSERT_FALSE(files.empty()) << "no fixture in " << dir;
    for (const auto& file : files) {
        const auto source = read_file(file.string());
        const auto actual = ulsp::analysis::extract::dump(extract(GetParam(), source), source);
        const auto golden = file.string() + std::string(kGoldenSuffix);
        if (updating()) {
            std::ofstream(golden, std::ios::binary) << actual;
            continue;
        }
        ASSERT_TRUE(fs::exists(golden)) << golden << " missing; generate it with `bin/dev golden`";
        EXPECT_EQ(read_file(golden), actual)
            << file << ": FileFacts changed. If intended: `bin/dev golden`, then review the diff.";
    }
}

TEST(GoldenFixtures, CSharpRoutesKeepTheDefinitionIdentityColumnAligned) {
    using ulsp::analysis::extract::DefKind;
    const auto facts =
        extract("csharp", "class App { void Start() { app.MapGet(\"/x\", () => 0); } }\n"
                          "class Item<T> {}\n");
    ASSERT_EQ(facts.defs.csharp_identity.size(), facts.defs.size());
    bool saw_route = false;
    bool saw_item = false;
    for (std::size_t row = 0; row < facts.defs.size(); ++row) {
        const auto key = facts.str(facts.defs.csharp_identity[row]);
        if (facts.defs.kind[row] == DefKind::route) {
            EXPECT_TRUE(key.empty());
            saw_route = true;
        } else if (facts.str(facts.defs.name[row]) == "Item") {
            EXPECT_EQ(key, "Item`1");
            saw_item = true;
        }
    }
    EXPECT_TRUE(saw_route);
    EXPECT_TRUE(saw_item);
}

TEST(GoldenFixtures, CSharpIdentityKeepsEveryDeclaringTypeSegment) {
    using ulsp::analysis::extract::DefKind;
    const auto facts = extract("csharp", "namespace Shop; class Till { class Row {} } "
                                         "class Till<T> { class Row {} } class Till<T,U> {}");
    ASSERT_EQ(facts.defs.csharp_identity.size(), facts.defs.size());
    std::vector<std::string_view> keys;
    for (std::size_t row = 0; row < facts.defs.size(); ++row) {
        const auto identity = facts.str(facts.defs.csharp_identity[row]);
        if (facts.defs.kind[row] == DefKind::module) {
            EXPECT_TRUE(identity.empty());
        } else if (facts.defs.kind[row] == DefKind::class_) {
            keys.push_back(identity);
        }
    }
    std::ranges::sort(keys);
    EXPECT_EQ(keys,
              (std::vector<std::string_view>{"Shop.Till`0", "Shop.Till`0.Row`0", "Shop.Till`1",
                                             "Shop.Till`1.Row`0", "Shop.Till`2"}));
}

// The required set; a fixture directory not listed here fails below.
const std::vector<std::string> kLanguages{
    "c",   "cpp", "csharp", "elixir", "go",   "java",  "javascript", "kotlin",
    "lua", "php", "python", "ruby",   "rust", "swift", "typescript", "tsx"};

INSTANTIATE_TEST_SUITE_P(Languages, GoldenTest, ::testing::ValuesIn(kLanguages),
                         [](const auto& param_info) { return param_info.param; });

TEST(GoldenFixtures, EveryFixtureDirectoryIsTested) {
    const std::set<std::string> listed(kLanguages.begin(), kLanguages.end());
    for (const auto& entry : fs::directory_iterator(ULSP_ANALYSIS_FIXTURES)) {
        // search/ is the search suite's corpus, not a language (search_quality_test).
        if (entry.is_directory() && entry.path().filename() != "search") {
            EXPECT_TRUE(listed.contains(entry.path().filename().string()))
                << entry.path() << " has fixtures no test runs; add it to kLanguages";
        }
    }
}

} // namespace
