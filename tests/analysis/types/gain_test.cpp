// What Tier 3 adds over Tier 2 on the projects under types/projects/: each
// count pinned, and not one certain edge lost.
#include "../project.hpp"
#include "scip.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

struct Gain {
    std::string language;
    /// Calls on what only a type can tell apart (`Store.get`, `Cache.get`).
    std::size_t candidate_to_certain;
    std::size_t heuristic_to_resolved;
    /// Calls no lookup made before (C: through a function pointer field).
    std::size_t unresolved_to_certain;
};

class TypedGain : public ::testing::TestWithParam<Gain> {};

TEST_P(TypedGain, IsPinnedAndLosesNoCertainEdge) {
    const auto& gain = GetParam();
    const auto p =
        test::measure(test::read_tree(std::filesystem::path(ULSP_TYPES_PROJECTS) / gain.language));
    std::cout << "[ gain ] types/projects/" << gain.language << ": " << p.report() << '\n';
    EXPECT_EQ(p.candidate_to_certain, gain.candidate_to_certain) << p.report();
    EXPECT_EQ(p.heuristic_to_resolved, gain.heuristic_to_resolved) << p.report();
    EXPECT_EQ(p.unresolved_to_certain, gain.unresolved_to_certain) << p.report();
    EXPECT_EQ(p.lost_certain, 0U) << p.report();
}

INSTANTIATE_TEST_SUITE_P(Languages, TypedGain,
                         ::testing::Values(Gain{"ruby", 13, 2, 0}, Gain{"csharp", 11, 6, 0},
                                           Gain{"kotlin", 4, 10, 0}, Gain{"php", 8, 11, 0},
                                           Gain{"swift", 12, 11, 0}, Gain{"c", 18, 6, 0}),
                         [](const auto& param_info) { return param_info.param.language; });

} // namespace
