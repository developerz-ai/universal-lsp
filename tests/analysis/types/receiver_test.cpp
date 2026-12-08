// Tier 3 receiver typing in resolution: the projects under types/projects/
// resolve to `_expected.edges` (a golden, like tests/analysis/fixtures/*/
// resolve), and the gain over Tier 2 alone is pinned — upgrades counted, and
// not one Tier 2 certain edge lost.
#include "../project.hpp"
#include "precision.hpp"

#include <gtest/gtest.h>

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

fs::path project(std::string_view language) {
    return fs::path(ULSP_TYPES_PROJECTS) / language;
}

class TypedProject : public ::testing::TestWithParam<std::string> {};

TEST_P(TypedProject, ResolvesToTheGoldenEdges) {
    const auto dir = project(GetParam());
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(g, test::read_tree(dir));
    const auto actual = test::reference_edges(g);
    const auto golden = (dir / "_expected.edges").string();
    if (updating()) {
        std::ofstream(golden, std::ios::binary) << actual;
        return;
    }
    EXPECT_EQ(test::read_file(golden), actual)
        << GetParam()
        << ": resolved edges changed. If intended: `bin/dev golden`, review the diff.";
}

INSTANTIATE_TEST_SUITE_P(Languages, TypedProject, ::testing::Values("typescript", "lua"),
                         [](const auto& param_info) { return param_info.param; });

TEST(TypedReceivers, TypeScriptUpgradesCandidatesAndLosesNothing) {
    const auto p = test::measure(test::read_tree(project("typescript")));
    // repo.save, repo.find (a factory's declared type, across files),
    // pick(..).put (a local function's return), alias.put (an alias): each a
    // candidate set over Store/Cache/Repo before; s.get was a lexical
    // `heuristic` edge and is `resolved` now.
    EXPECT_EQ(p.candidate_to_certain, 4U) << p.report();
    EXPECT_EQ(p.heuristic_to_resolved, 1U) << p.report();
    EXPECT_EQ(p.lost_certain, 0U) << p.report();
    EXPECT_GE(p.typed_receivers, 5U) << p.report();
}

TEST(TypedReceivers, TheResolveFixturesGainAndLoseNothing) {
    for (const auto* language : {"typescript", "lua"}) {
        const auto dir = fs::path(ULSP_ANALYSIS_FIXTURES) / language / "resolve";
        const auto p = test::measure(test::read_tree(dir));
        EXPECT_EQ(p.lost_certain, 0U) << language << ": " << p.report();
        std::cout << "[ precision ] fixtures/" << language << "/resolve: " << p.report() << '\n';
    }
}

TEST(TypedReceivers, LuaMetatableClassesResolveTheirMethods) {
    const auto p = test::measure(test::read_tree(project("lua")));
    // acc:deposit -> Account.deposit, w:deposit -> Wallet.deposit; the
    // untyped `unknown_thing:deposit` stays a candidate pair.
    EXPECT_EQ(p.candidate_to_certain, 2U) << p.report();
    EXPECT_EQ(p.lost_certain, 0U) << p.report();
}

} // namespace
