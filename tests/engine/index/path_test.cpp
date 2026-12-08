// dependency_path: certain edges only unless heuristic routes are allowed,
// and even then the fewest uncertain hops first. A guessed edge must never
// silently route an answer (QA round 1: `path` went 12 hops through vendored
// code over references_candidate edges).
#include "index_fixture.hpp"

namespace ulsp::test {
namespace {

// `x.fetch()` on an untyped receiver: calls_candidate to Alpha.fetch and
// Beta.fetch. `helper` reaches Alpha.fetch both ways: a candidate call (one
// hop) and certainly, through the class it instantiates (two hops).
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
                                 "    return Alpha().fetch()\n";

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

TEST_F(DependencyPath, NoPathAtAll) {
    const auto none = indexer::dependency_path(*snap_, node("Beta.fetch"), node("guess"), true);
    EXPECT_FALSE(none.path.has_value());
    EXPECT_FALSE(none.uncertain_exists);
}

} // namespace
} // namespace ulsp::test
