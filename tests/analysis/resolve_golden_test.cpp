// Resolution goldens: every tests/analysis/fixtures/<language>/resolve/ is a
// small multi-file project; its non-`contains` edges, with provenance and
// candidate counts, must equal `_expected.edges` beside it. Regenerate with
// `bin/dev golden` and review the diff — each line is a claim about the code.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::analysis;

bool updating() {
    const char* v = std::getenv(
        "ULSP_UPDATE_GOLDEN"); // NOLINT(concurrency-mt-unsafe): read once, before threads
    return v != nullptr && std::string_view(v) == "1";
}

class ResolveGolden : public ::testing::TestWithParam<std::string> {};

TEST_P(ResolveGolden, MatchesExpectedEdges) {
    const fs::path dir = fs::path(ULSP_ANALYSIS_FIXTURES) / GetParam() / "resolve";
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(g, test::read_tree(dir));
    const auto actual = test::reference_edges(g);
    const auto golden = (dir / "_expected.edges").string();
    if (updating()) {
        std::ofstream(golden, std::ios::binary) << actual;
        return;
    }
    ASSERT_TRUE(fs::exists(golden)) << golden << " missing; generate it with `bin/dev golden`";
    EXPECT_EQ(test::read_file(golden), actual)
        << GetParam()
        << ": resolved edges changed. If intended: `bin/dev golden`, review the diff.";
}

const std::vector<std::string> kLanguages{"c",      "cpp",        "csharp", "elixir", "go",
                                          "java",   "javascript", "kotlin", "lua",    "php",
                                          "python", "ruby",       "rust",   "swift",  "typescript"};

INSTANTIATE_TEST_SUITE_P(Languages, ResolveGolden, ::testing::ValuesIn(kLanguages),
                         [](const auto& param_info) { return param_info.param; });

TEST(ResolveFixtures, EveryResolveProjectIsTested) {
    for (const auto& entry : fs::directory_iterator(ULSP_ANALYSIS_FIXTURES)) {
        if (fs::is_directory(entry.path() / "resolve")) {
            EXPECT_NE(std::ranges::find(kLanguages, entry.path().filename().string()),
                      kLanguages.end())
                << entry.path() << "/resolve has a project no test runs; add it to kLanguages";
        }
    }
}

} // namespace
