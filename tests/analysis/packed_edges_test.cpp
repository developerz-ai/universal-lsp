// What the resolver keeps of a file's edges (src/resolve/packed_edges.hpp) is what it was
// given, in half of the bytes at most.
#include "analysis/graph/vocabulary.hpp"
#include "resolve/packed_edges.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <random>
#include <tuple>
#include <vector>

namespace {

using namespace ulsp::analysis;
using resolve::PackedEdges;
using resolve::ResolvedEdge;

TEST(PackedEdges, AreWhatWasPacked) {
    constexpr auto most = std::numeric_limits<std::uint32_t>::max();
    const std::vector<ResolvedEdge> edges{
        {.from_def = 0, .to = {0, 0}},
        {.from_def = most, .to = {most - 1, most}, .kind = graph::kLastEdgeKind},
        {.from_def = 0, .to = {0, most}, .provenance = graph::Provenance::synthesized},
        {.from_def = 7,
         .to = {3, 9},
         .kind = graph::EdgeKind::calls_candidate,
         .provenance = graph::Provenance::heuristic,
         .candidates = std::numeric_limits<std::uint16_t>::max()},
        {.from_def = 7,
         .to = {4, 1},
         .kind = graph::EdgeKind::calls_candidate,
         .provenance = graph::Provenance::heuristic,
         .candidates = std::numeric_limits<std::uint16_t>::max()},
    };
    EXPECT_EQ(PackedEdges(edges).edges(), edges);
    EXPECT_TRUE(PackedEdges().edges().empty());
    EXPECT_TRUE(PackedEdges(std::vector<ResolvedEdge>{}).edges().empty());
}

TEST(PackedEdges, TakeHalfOfTheBytesAtMost) {
    std::mt19937 random(5);
    std::vector<ResolvedEdge> edges;
    for (std::uint32_t i = 0; i < 1000; ++i) {
        edges.push_back(
            {.from_def = i / 8,
             .to = {static_cast<std::uint32_t>(random() % 3000),
                    static_cast<std::uint32_t>(random() % 200)},
             .kind = i % 8 < 3 ? graph::EdgeKind::calls : graph::EdgeKind::calls_candidate,
             .candidates = static_cast<std::uint16_t>(i % 8 < 3 ? 0 : 5)});
    }
    std::ranges::sort(edges, {}, [](const ResolvedEdge& e) {
        return std::tuple{e.from_def, e.to.file, e.to.def};
    });
    const PackedEdges packed(edges);
    EXPECT_EQ(packed.edges(), edges);
    EXPECT_LE(packed.memory_bytes(), edges.size() * sizeof(ResolvedEdge) / 2)
        << "targets anywhere in 3000 files, the worst there is";
}

} // namespace
