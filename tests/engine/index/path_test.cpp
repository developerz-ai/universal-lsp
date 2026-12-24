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
// Beta.fetch. `helper` reaches Alpha.fetch both ways: a candidate call on a
// receiver no tier types (one hop) and certainly, through the class it
// instantiates (two hops). `typed` calls it through a receiver only a
// lexical hint types (Tier 3 sees `a` assigned two types: unknown):
// provenance `heuristic` on a plain `calls` edge, no candidate count.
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
                                 "    return (Alpha() or None).fetch()\n\n\n"
                                 "def typed():\n"
                                 "    a = Alpha()\n"
                                 "    a.fetch()\n"
                                 "    a = None\n"
                                 "    return a\n";

// `both` calls Gamma.load as a guess (one hop) and certainly through
// `direct` (two hops). `indirect` is guess-only: it reaches Gamma.load through
// an untyped receiver, never over a certain edge.
constexpr const char* kRoutes = "class Gamma:\n"
                                "    def load(self):\n"
                                "        return 1\n\n"
                                "    def chain(self):\n"
                                "        return 3\n\n\n"
                                "class Delta:\n"
                                "    def load(self):\n"
                                "        return 2\n\n"
                                "    def chain(self):\n"
                                "        return 4\n\n\n"
                                "def direct():\n"
                                "    return Gamma.load(Gamma())\n\n\n"
                                "def both(x):\n"
                                "    x.load()\n"
                                "    return direct()\n\n\n"
                                "def indirect(g):\n"
                                "    return g.load()\n\n\n"
                                "def chain_mid():\n"
                                "    return Gamma.chain(Gamma())\n\n\n"
                                "def chain_leaf():\n"
                                "    return 0\n\n\n"
                                "def guess_mid(x):\n"
                                "    return x.chain_mid()\n\n\n"
                                "def chain_mid_other():\n"
                                "    return 0\n";

// `kp_top` reaches `kp_target` three ways, each of a different length.
constexpr const char* kAlternatives = "def kp_target():\n"
                                      "    return 1\n\n\n"
                                      "def kp_short():\n"
                                      "    return kp_target()\n\n\n"
                                      "def kp_mid():\n"
                                      "    return kp_target()\n\n\n"
                                      "def kp_long():\n"
                                      "    return kp_mid()\n\n\n"
                                      "def kp_longest():\n"
                                      "    return kp_long()\n\n\n"
                                      "def kp_top():\n"
                                      "    kp_short()\n"
                                      "    kp_long()\n"
                                      "    return kp_longest()\n";

// A chain longer than the stop's polling interval inside one walk, and a
// fan: `kf_top` calls 30 `kf_mid_*`, each of which calls the same 30
// `kf_leaf_*`, each of which calls `kf_sink` — 900 routes over 62 nodes.
std::string chain_and_fan() {
    constexpr int links = 1300;
    std::string text = "def kc_" + std::to_string(links) + "():\n    return 0\n\n\n";
    for (int i = links - 1; i >= 0; --i) {
        text += "def kc_" + std::to_string(i) + "():\n    return kc_" + std::to_string(i + 1) +
                "()\n\n\n";
    }
    constexpr int width = 30;
    text += "def kf_sink():\n    return 0\n\n\n";
    std::string leaves;
    std::string mids;
    for (int i = 0; i < width; ++i) {
        text += "def kf_leaf_" + std::to_string(i) + "():\n    return kf_sink()\n\n\n";
        leaves += "    kf_leaf_" + std::to_string(i) + "()\n";
        mids += "    kf_mid_" + std::to_string(i) + "()\n";
    }
    for (int i = 0; i < width; ++i) {
        text += "def kf_mid_" + std::to_string(i) + "():\n" + leaves + "\n\n";
    }
    return text + "def kf_top():\n" + mids;
}

class DependencyPath : public IndexFixture {
protected:
    void SetUp() override {
        spit(repo() / "guesses/m.py", kGuesses);
        spit(repo() / "guesses/routes.py", kRoutes);
        spit(repo() / "guesses/alternatives.py", kAlternatives);
        spit(repo() / "guesses/chain_and_fan.py", chain_and_fan());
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
    const auto certain_only = indexer::impact(*snap_, {node("Alpha.fetch")}, 3, false);
    EXPECT_TRUE(certain_only.items.empty()); // `guess`, `helper`, `typed` only maybe call it
    EXPECT_EQ(certain_only.uncertain, 3U);

    // Opted in, every dependent is uncertain: `sure` reaches it over a
    // certain call to `helper`, but `helper`'s own call is a guess.
    const auto all = indexer::impact(*snap_, {node("Alpha.fetch")}, 3, true);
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
        const auto im = indexer::impact(*snap_, {node("helper")}, 3, allow);
        ASSERT_EQ(im.items.size(), 1U) << allow;
        EXPECT_EQ(indexer::view(*snap_, im.items[0].node).name, "sure");
        EXPECT_FALSE(im.items[0].heuristic) << allow;
    }
}

TEST_F(DependencyPath, ImpactGivesAProvenDependentItsCertainRoute) {
    const auto item = [&](const indexer::Impact& im, std::string_view name) {
        const auto it = std::ranges::find_if(
            im.items, [&](const auto& i) { return indexer::view(*snap_, i.node).name == name; });
        EXPECT_NE(it, im.items.end()) << name;
        return it == im.items.end() ? indexer::ImpactItem{} : *it;
    };
    // Depth 1: only the guess reaches `both`.
    const auto shallow = indexer::impact(*snap_, {node("Gamma.load")}, 1, true);
    EXPECT_FALSE(item(shallow, "direct").heuristic);
    EXPECT_TRUE(item(shallow, "both").heuristic);
    // Depth 2: the certain route through `direct` proves it; its depth and
    // edge are that route's, not the guess's.
    const auto deep = indexer::impact(*snap_, {node("Gamma.load")}, 2, true);
    const auto both = item(deep, "both");
    EXPECT_FALSE(both.heuristic);
    EXPECT_EQ(both.depth, 2U);
    EXPECT_EQ(both.via, analysis::graph::EdgeKind::calls);
}

TEST_F(DependencyPath, ImpactIsDeeperOnlyWhenAFollowedRouteGoesOn) {
    // The guess reaches `both` at depth 1, where the certain route through
    // `direct` would otherwise make the certain walk appear incomplete.
    const auto certain = indexer::impact(*snap_, {node("Gamma.load")}, 1, false);
    ASSERT_EQ(certain.items.size(), 1U);
    EXPECT_EQ(indexer::view(*snap_, certain.items[0].node).name, "direct");
    EXPECT_TRUE(certain.deeper);

    const auto wide = indexer::impact(*snap_, {node("Gamma.load")}, 1, true);
    std::vector<std::string> reached;
    for (const auto& item : wide.items) {
        reached.push_back(indexer::view(*snap_, item.node).name);
    }
    std::ranges::sort(reached);
    EXPECT_EQ(reached, (std::vector<std::string>{"both", "direct", "indirect"}));
    EXPECT_FALSE(wide.deeper);
}

TEST_F(DependencyPath, ImpactIsDeeperAlongAGuessItFollows) {
    // chain_leaf... calls `chain_mid` through an untyped receiver, two hops away.
    EXPECT_FALSE(indexer::impact(*snap_, {node("Gamma.chain")}, 1, false).deeper);
    EXPECT_FALSE(indexer::impact(*snap_, {node("Gamma.chain")}, 1, false).cut);
    const auto im = indexer::impact(*snap_, {node("Gamma.chain")}, 1, true);
    ASSERT_EQ(im.items.size(), 1U);
    EXPECT_TRUE(im.deeper);
}

// A walk its caller stops keeps what it reached and says that it stopped.
TEST_F(DependencyPath, AStoppedImpactSaysSo) {
    const auto whole = indexer::impact(*snap_, {node("Gamma.load")}, 2, true);
    ASSERT_FALSE(whole.items.empty());
    EXPECT_FALSE(whole.cut);
    const auto none = indexer::impact(*snap_, {node("Gamma.load")}, 2, true, [] { return true; });
    EXPECT_TRUE(none.cut);
    EXPECT_TRUE(none.items.empty());
    int left = 1;
    const auto some =
        indexer::impact(*snap_, {node("Gamma.load")}, 2, true, [&] { return left-- <= 0; });
    EXPECT_TRUE(some.cut);
    EXPECT_LE(some.items.size(), whole.items.size());
    const std::vector asked{node("Gamma.load")};
    const auto tests = indexer::tests_reaching(*snap_, asked, 2, [] { return false; });
    EXPECT_EQ(tests.front().files, whole.tests);
    EXPECT_FALSE(tests.front().cut);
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

TEST_F(DependencyPath, KBestPathsAreLooplessDistinctAndBestFirst) {
    const auto from = node("kp_top");
    const auto to = node("kp_target");
    const auto found = indexer::dependency_paths(*snap_, from, to, false, 5, 12, nullptr);
    ASSERT_EQ(found.paths.size(), 3U); // asked for five: there are three
    EXPECT_FALSE(found.truncated);
    EXPECT_EQ(names(found.paths[0]), (std::vector<std::string>{"kp_top", "kp_short", "kp_target"}));
    EXPECT_EQ(names(found.paths[1]),
              (std::vector<std::string>{"kp_top", "kp_long", "kp_mid", "kp_target"}));
    EXPECT_EQ(names(found.paths[2]),
              (std::vector<std::string>{"kp_top", "kp_longest", "kp_long", "kp_mid", "kp_target"}));
    for (const auto& path : found.paths) {
        ASSERT_EQ(path.edges.size() + 1, path.nodes.size());
        EXPECT_EQ(path.uncertain, 0U);
        auto sorted = path.nodes;
        std::ranges::sort(sorted);
        EXPECT_EQ(std::ranges::adjacent_find(sorted), sorted.end()) << "a node repeats";
        for (std::size_t i = 0; i < path.edges.size(); ++i) {
            EXPECT_EQ(path.edges[i].node, path.nodes[i + 1]);
        }
    }

    const auto two = indexer::dependency_paths(*snap_, from, to, false, 2, 12, nullptr);
    ASSERT_EQ(two.paths.size(), 2U);
    EXPECT_EQ(two.paths[1].nodes, found.paths[1].nodes) << "k is a prefix of a larger k";

    // k = 1 is dependency_path.
    const auto one = indexer::dependency_paths(*snap_, from, to, false, 1, 12, nullptr);
    const auto single = indexer::dependency_path(*snap_, from, to, false);
    ASSERT_EQ(one.paths.size(), 1U);
    ASSERT_TRUE(single.path.has_value());
    EXPECT_EQ(one.paths[0].nodes, single.path->nodes);
}

TEST_F(DependencyPath, KBestPathsKeepTheCertainRule) {
    const auto refused = indexer::dependency_paths(*snap_, node("guess"), node("Alpha.fetch"),
                                                   false, 3, 12, nullptr);
    EXPECT_TRUE(refused.paths.empty());
    EXPECT_TRUE(refused.uncertain_exists);

    // Allowed, the certain route still comes first and the guess after it.
    const auto found =
        indexer::dependency_paths(*snap_, node("sure"), node("Alpha.fetch"), true, 5, 12, nullptr);
    ASSERT_GE(found.paths.size(), 2U);
    EXPECT_EQ(found.paths[0].uncertain, 0U);
    EXPECT_EQ(names(found.paths[0]),
              (std::vector<std::string>{"sure", "helper", "Alpha", "Alpha.fetch"}));
    for (std::size_t i = 1; i < found.paths.size(); ++i) {
        const auto& a = found.paths[i - 1];
        const auto& b = found.paths[i];
        EXPECT_NE(a.nodes, b.nodes);
        EXPECT_LE(std::make_pair(a.uncertain, a.edges.size()),
                  std::make_pair(b.uncertain, b.edges.size()));
    }
    EXPECT_TRUE(std::ranges::any_of(found.paths, [&](const auto& path) {
        return path.uncertain == 1 &&
               names(path) == std::vector<std::string>{"sure", "helper", "Alpha.fetch"};
    }));
}

TEST_F(DependencyPath, KBestPathsStopWhenTold) {
    // The stop is polled inside every walk, the first included: a search cut
    // before it proved anything answers nothing, and says it was cut.
    const auto at_once = indexer::dependency_paths(*snap_, node("kp_top"), node("kp_target"), false,
                                                   3, 12, [] { return true; });
    EXPECT_TRUE(at_once.paths.empty());
    EXPECT_TRUE(at_once.truncated);

    // Cut after the first walk: the best path is kept, the rest is unknown.
    int polls = 0;
    const auto later = indexer::dependency_paths(*snap_, node("kp_top"), node("kp_target"), false,
                                                 3, 12, [&] { return ++polls > 1; });
    EXPECT_EQ(later.paths.size(), 1U);
    EXPECT_TRUE(later.truncated);
}

// One walk, 1300 hops from its target: the stop is polled inside it, not only
// as it starts. A stop that fires on its second poll ends the walk before the
// target — with polling at entry alone there is no second poll and the walk
// finishes. Both walks: the unbounded one (k = 1) and the bounded one.
TEST_F(DependencyPath, AWalkPollsTheStopWhileItRuns) {
    for (const std::size_t k : {1U, 2U}) {
        int polls = 0;
        const auto cut = indexer::dependency_paths(*snap_, node("kc_0"), node("kc_1300"), false, k,
                                                   5000, [&] { return ++polls > 1; });
        EXPECT_TRUE(cut.paths.empty()) << k;
        EXPECT_TRUE(cut.truncated) << k;
        EXPECT_EQ(polls, 2) << k;
        const auto whole = indexer::dependency_paths(*snap_, node("kc_0"), node("kc_1300"), false,
                                                     k, 5000, nullptr);
        ASSERT_EQ(whole.paths.size(), 1U) << k;
        EXPECT_EQ(whole.paths[0].edges.size(), 1300U) << k;
        EXPECT_FALSE(whole.truncated) << k;
    }
}

// 900 equal routes through 62 nodes: a node reached again at the same hop
// count and no better queues no second label. Without that the first walk
// alone queues one label per (caller, target) pair — over 900.
TEST_F(DependencyPath, EqualArrivalsQueueOneLabelPerNodeAndHopCount) {
    const auto one = indexer::dependency_paths(*snap_, node("kf_top"), node("kf_sink"), false, 2, 3,
                                               [] { return false; });
    ASSERT_EQ(one.paths.size(), 2U);
    EXPECT_EQ(one.paths[0].edges.size(), 3U);
    EXPECT_EQ(one.paths[1].edges.size(), 3U);
    // Four walks (the first, three spurs), each over at most 62 nodes.
    EXPECT_LE(one.labels, 4U * 62U) << "labels queued";
    EXPECT_GT(one.labels, 0U);
}

// With guesses allowed and a direct guessed route within the limit, the
// bounded search answers before any walk beyond the limit: a deadline that
// leaves time for one walk still shows the route (it used to be spent on the
// unbounded search for the certain route, which cannot be shown).
TEST_F(DependencyPath, TheBoundedSearchRunsBeforeAnyWalkBeyondTheLimit) {
    int polls = 0;
    const auto found = indexer::dependency_paths(*snap_, node("sure"), node("Alpha.fetch"), true, 2,
                                                 2, [&] { return ++polls > 1; });
    ASSERT_EQ(found.paths.size(), 1U);
    EXPECT_EQ(names(found.paths[0]), (std::vector<std::string>{"sure", "helper", "Alpha.fetch"}));
    EXPECT_TRUE(found.truncated) << "the second route was not searched";
    EXPECT_FALSE(found.fewer_guesses_beyond.has_value());

    // Nothing fits and the walk that would say why is cut: the routes are
    // settled (none), the explanation is not.
    polls = 0;
    const auto none = indexer::dependency_paths(*snap_, node("kp_top"), node("kp_target"), false, 2,
                                                1, [&] { return ++polls > 1; });
    EXPECT_TRUE(none.paths.empty());
    EXPECT_FALSE(none.truncated);
    EXPECT_TRUE(none.unexplained);
    EXPECT_FALSE(none.shortest_beyond.has_value());

    // k = 1: the certain walk finds nothing, and only the probe for a guessed
    // route is cut. No path is the answer; what is unknown is the explanation.
    polls = 0;
    const auto probe = indexer::dependency_paths(*snap_, node("guess"), node("Alpha.fetch"), false,
                                                 1, 6, [&] { return ++polls > 1; });
    EXPECT_TRUE(probe.paths.empty());
    EXPECT_FALSE(probe.truncated) << "the search for a certain path finished";
    EXPECT_TRUE(probe.unexplained);
    EXPECT_FALSE(probe.uncertain_exists);
    EXPECT_EQ(polls, 2);
}

TEST_F(DependencyPath, KBestPathsStayWithinTheHopLimit) {
    const auto from = node("kp_top");
    const auto to = node("kp_target");
    // Three routes of 2, 3 and 4 hops: the limit cuts the list, never a route.
    for (const auto& [max_hops, expected] :
         std::vector<std::pair<std::uint32_t, std::size_t>>{{4, 3}, {3, 2}, {2, 1}}) {
        const auto found = indexer::dependency_paths(*snap_, from, to, false, 5, max_hops, nullptr);
        EXPECT_EQ(found.paths.size(), expected) << max_hops;
        EXPECT_FALSE(found.shortest_beyond.has_value()) << max_hops;
        for (const auto& path : found.paths) {
            EXPECT_LE(path.edges.size(), max_hops);
        }
    }
    // Nothing fits: one bounded walk says so, one walk beyond the limit says
    // why — and no spur is searched.
    int polls = 0;
    const auto none = indexer::dependency_paths(*snap_, from, to, false, 5, 1, [&] {
        ++polls;
        return false;
    });
    EXPECT_TRUE(none.paths.empty());
    ASSERT_TRUE(none.shortest_beyond.has_value());
    EXPECT_EQ(none.shortest_beyond->edges.size(), 2U);
    EXPECT_FALSE(none.truncated);
    EXPECT_FALSE(none.unexplained);
    EXPECT_EQ(polls, 2) << "the bounded walk, then the one that explains";
}

// With guesses allowed the best path (fewest guesses) may be too long while a
// route that guesses more fits: `sure` reaches Alpha.fetch certainly in three
// hops, and in two through `helper`'s candidate call.
TEST_F(DependencyPath, KBestPathsFindAShorterGuessedRouteWhenTheBestIsOverTheLimit) {
    const auto from = node("sure");
    const auto to = node("Alpha.fetch");
    for (const std::size_t k : {1U, 2U}) { // k = 1 too: its best path does not fit, a guess does
        const auto found = indexer::dependency_paths(*snap_, from, to, true, k, 2, nullptr);
        ASSERT_TRUE(found.fewer_guesses_beyond.has_value()) << k;
        EXPECT_EQ(found.fewer_guesses_beyond->edges.size(), 3U) << k;
        EXPECT_EQ(found.fewer_guesses_beyond->uncertain, 0U) << k;
        EXPECT_FALSE(found.shortest_beyond.has_value()) << k;
        ASSERT_GE(found.paths.size(), 1U) << k;
        EXPECT_EQ(names(found.paths[0]),
                  (std::vector<std::string>{"sure", "helper", "Alpha.fetch"}));
        EXPECT_EQ(found.paths[0].uncertain, 1U) << k;
        for (const auto& path : found.paths) {
            EXPECT_LE(path.edges.size(), 2U);
        }
    }
}

// Nothing fits in one hop. "The shortest" is the two-hop guessed route, not
// the three-hop certain one the answer's order prefers (PR #288 review).
TEST_F(DependencyPath, TheShortestRouteBeyondTheLimitIsCountedInHops) {
    for (const std::size_t k : {1U, 2U}) {
        const auto none = indexer::dependency_paths(*snap_, node("sure"), node("Alpha.fetch"), true,
                                                    k, 1, nullptr);
        EXPECT_TRUE(none.paths.empty()) << k;
        ASSERT_TRUE(none.shortest_beyond.has_value()) << k;
        EXPECT_EQ(names(*none.shortest_beyond),
                  (std::vector<std::string>{"sure", "helper", "Alpha.fetch"}));
        EXPECT_EQ(none.shortest_beyond->uncertain, 1U) << k;
        EXPECT_FALSE(none.fewer_guesses_beyond.has_value()) << k;
    }
    // On certain edges alone the shortest is the certain route.
    const auto certain =
        indexer::dependency_paths(*snap_, node("sure"), node("Alpha.fetch"), false, 2, 1, nullptr);
    ASSERT_TRUE(certain.shortest_beyond.has_value());
    EXPECT_EQ(certain.shortest_beyond->edges.size(), 3U);
}

TEST_F(DependencyPath, NoPathAtAll) {
    const auto none = indexer::dependency_path(*snap_, node("Beta.fetch"), node("guess"), true);
    EXPECT_FALSE(none.path.has_value());
    EXPECT_FALSE(none.uncertain_exists);
}

} // namespace
} // namespace ulsp::test
