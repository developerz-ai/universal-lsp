// dependency_path: certain edges only unless heuristic routes are allowed,
// and even then the fewest uncertain hops first. A guessed edge must never
// silently route an answer (QA round 1: `path` went 12 hops through vendored
// code over references_candidate edges). impact and relations follow the
// same rule (ADR 0010, #152): guesses are counted, followed only on request.
#include "index_fixture.hpp"

#include <algorithm>

namespace ulsp::test {
namespace {

// `x.fetch()` on an untyped receiver: calls_candidate to Alpha.fetch and
// Beta.fetch. `helper` reaches Alpha.fetch both ways: a candidate call (one
// hop) and certainly, through the class it instantiates (two hops). `typed`
// calls it through a receiver typed by a lexical hint: provenance
// `heuristic` on a plain `calls` edge, no candidate count.
constexpr const char* kGuesses = "class Alpha:\n"
                                 "    def fetch(self):\n"
                                 "        return 1\n\n\n"
                                 "class Beta:\n"
                                 "    def fetch(self):\n"
                                 "        return 2\n\n\n"
                                 "def guess(x):\n"
                                 "    return x.fetch()\n\n\n"
                                 "def sure():\n"
                                 "    return helper()\n\n\n"
                                 "def helper():\n"
                                 "    return Alpha().fetch()\n\n\n"
                                 "def typed():\n"
                                 "    a = Alpha()\n"
                                 "    return a.fetch()\n";

class DependencyPath : public IndexFixture {
protected:
    void SetUp() override {
        spit(repo() / "guesses/m.py", kGuesses);
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::uint32_t node(std::string_view spec) const {
        const auto rows = indexer::resolve_symbol(*snap_, spec);
        EXPECT_EQ(rows.size(), 1U) << spec;
        return rows.empty() ? indexer::kNoIndex : snap_->row_node(rows.front());
    }

    std::vector<std::string> names(const indexer::DependencyPath& path) const {
        std::vector<std::string> out;
        for (const auto n : path.nodes) {
            out.push_back(indexer::view(*snap_, n).name);
        }
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(DependencyPath, RefusesCandidateEdgesUnlessAllowed) {
    const auto refused =
        indexer::dependency_path(*snap_, node("guess"), node("Alpha.fetch"), false);
    EXPECT_FALSE(refused.path.has_value());
    EXPECT_TRUE(refused.uncertain_exists); // the answer says a heuristic route exists

    const auto allowed = indexer::dependency_path(*snap_, node("guess"), node("Alpha.fetch"), true);
    ASSERT_TRUE(allowed.path.has_value());
    EXPECT_EQ(allowed.path->uncertain, 1U);
    ASSERT_EQ(allowed.path->edges.size(), 1U);
    EXPECT_EQ(allowed.path->edges[0].kind, analysis::graph::EdgeKind::calls_candidate);
    EXPECT_FALSE(indexer::certain(allowed.path->edges[0]));
}

TEST_F(DependencyPath, PrefersALongerCertainRouteOverAShorterGuess) {
    for (const bool allow : {false, true}) {
        const auto found =
            indexer::dependency_path(*snap_, node("sure"), node("Alpha.fetch"), allow);
        ASSERT_TRUE(found.path.has_value()) << allow;
        EXPECT_EQ(found.path->uncertain, 0U) << allow;
        EXPECT_EQ(names(*found.path),
                  (std::vector<std::string>{"sure", "helper", "Alpha", "Alpha.fetch"}));
        for (const auto& e : found.path->edges) {
            EXPECT_TRUE(indexer::certain(e)) << analysis::graph::to_string(e.kind);
        }
    }
}

TEST_F(DependencyPath, ImpactCountsGuessedDependentsWithoutFollowingThem) {
    const auto certain_only = indexer::impact(*snap_, {node("Alpha.fetch")}, 3, 100, false);
    EXPECT_TRUE(certain_only.items.empty()); // `guess`, `helper`, `typed` only maybe call it
    EXPECT_EQ(certain_only.uncertain, 3U);

    // Opted in, every dependent is uncertain: `sure` reaches it over a
    // certain call to `helper`, but `helper`'s own call is a guess.
    const auto all = indexer::impact(*snap_, {node("Alpha.fetch")}, 3, 100, true);
    std::vector<std::string> reached;
    for (const auto& item : all.items) {
        EXPECT_TRUE(item.heuristic) << indexer::view(*snap_, item.node).name;
        reached.push_back(indexer::view(*snap_, item.node).name);
    }
    std::ranges::sort(reached);
    EXPECT_EQ(reached, (std::vector<std::string>{"guess", "helper", "sure", "typed"}));
    EXPECT_EQ(all.uncertain, 0U);
}

TEST_F(DependencyPath, ImpactCallsADependentCertainWhenACertainRouteReachesIt) {
    // `sure` -> `helper` is certain; seen from `helper`, `sure` is certain
    // whichever walk reaches it.
    for (const bool allow : {false, true}) {
        const auto im = indexer::impact(*snap_, {node("helper")}, 3, 100, allow);
        ASSERT_EQ(im.items.size(), 1U) << allow;
        EXPECT_EQ(indexer::view(*snap_, im.items[0].node).name, "sure");
        EXPECT_FALSE(im.items[0].heuristic) << allow;
    }
}

TEST_F(DependencyPath, RelationsCountGuessedEdgesWithoutListingThem) {
    const auto certain_only = indexer::relations(*snap_, node("Alpha.fetch"), false);
    EXPECT_TRUE(certain_only.incoming.empty());
    EXPECT_EQ(certain_only.uncertain_incoming, 3U);

    const auto all = indexer::relations(*snap_, node("Alpha.fetch"), true);
    EXPECT_EQ(all.incoming.size(), 3U);
    EXPECT_EQ(all.uncertain_incoming, 0U);
    bool lexical = false; // a heuristic receiver, not a candidate, is left out too
    for (const auto& r : all.incoming) {
        EXPECT_FALSE(indexer::certain(r.edge));
        lexical = lexical || (r.edge.kind == analysis::graph::EdgeKind::calls &&
                              r.edge.provenance == analysis::graph::Provenance::heuristic);
    }
    EXPECT_TRUE(lexical);
}

TEST_F(DependencyPath, NoPathAtAll) {
    const auto none = indexer::dependency_path(*snap_, node("Beta.fetch"), node("guess"), true);
    EXPECT_FALSE(none.path.has_value());
    EXPECT_FALSE(none.uncertain_exists);
}

} // namespace
} // namespace ulsp::test
