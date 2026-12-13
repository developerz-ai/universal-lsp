// graph-lite/algo.h against naive references (algo_reference.hpp) on random
// graphs with fixed seeds — tombstones, an overlay and late ids included —
// and on hand-built fixtures: a cycle, a star, two components, self-loops and
// parallel edges. Plus the buffer convention and argument checks.
#include "graph-lite.h"

#include "algo_reference.hpp"
#include "model_test_support.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <set>

namespace {

namespace ref = graph_lite_test;

struct FilterDeleter {
    void operator()(graph_lite_filter* f) const { graph_lite_filter_destroy(f); }
};

using FilterPtr = std::unique_ptr<graph_lite_filter, FilterDeleter>;

FilterPtr make_filter(const std::set<graph_lite_tag>& nodes,
                      const std::set<graph_lite_tag>& edges) {
    graph_lite_filter* raw = nullptr;
    EXPECT_EQ(graph_lite_filter_create(&raw), GRAPH_LITE_OK);
    for (const graph_lite_tag t : nodes)
        EXPECT_EQ(graph_lite_filter_add_node_tag(raw, t), GRAPH_LITE_OK);
    for (const graph_lite_tag t : edges)
        EXPECT_EQ(graph_lite_filter_add_edge_tag(raw, t), GRAPH_LITE_OK);
    return FilterPtr(raw);
}

// n nodes with tags 0..2, m random edges with tags 0..1 (self-loops and
// parallel edges happen), then removals, so base, overlay and tombstones are
// all read.
GraphPtr random_graph(uint64_t seed, int n, int m) {
    std::mt19937_64 rng(seed);
    GraphPtr g = make_graph();
    Ids nodes;
    for (int i = 0; i < n; ++i)
        nodes.push_back(add_node(g.get(), rng() % 3));
    for (int i = 0; i < m; ++i)
        (void)add_edge(g.get(), nodes[rng() % nodes.size()], nodes[rng() % nodes.size()],
                       rng() % 2);
    for (int i = 0; i < n / 10; ++i)
        (void)graph_lite_remove_node(g.get(), nodes[rng() % nodes.size()]);
    for (int i = 0; i < n / 4; ++i) { // into the overlay; a removed endpoint just refuses
        graph_lite_id id = 0;
        (void)graph_lite_add_edge(g.get(), nodes[rng() % nodes.size()], nodes[rng() % nodes.size()],
                                  rng() % 2, &id);
    }
    return g;
}

struct Labels {
    Ids ids, labels;
    uint64_t groups = 0;
};

template <typename Fn>
Labels run_labels(Fn fn) {
    uint64_t count = 0;
    const graph_lite_status probe = fn(nullptr, nullptr, 0, &count, nullptr); // the size query
    EXPECT_EQ(probe, count == 0 ? GRAPH_LITE_OK : GRAPH_LITE_ERR_BUFFER_TOO_SMALL);
    Labels out;
    out.ids.resize(count);
    out.labels.resize(count);
    EXPECT_EQ(fn(out.ids.data(), out.labels.data(), count, &count, &out.groups), GRAPH_LITE_OK);
    return out;
}

Labels scc(const graph_lite_graph* g, const graph_lite_filter* f = nullptr) {
    return run_labels([&](graph_lite_id* i, graph_lite_id* l, uint64_t c, uint64_t* n,
                          uint64_t* k) { return graph_lite_scc(g, f, i, l, c, n, k); });
}

Labels wcc(const graph_lite_graph* g, const graph_lite_filter* f = nullptr) {
    return run_labels([&](graph_lite_id* i, graph_lite_id* l, uint64_t c, uint64_t* n,
                          uint64_t* k) { return graph_lite_wcc(g, f, i, l, c, n, k); });
}

Labels lpa(const graph_lite_graph* g, uint32_t rounds, const graph_lite_filter* f = nullptr) {
    return run_labels(
        [&](graph_lite_id* i, graph_lite_id* l, uint64_t c, uint64_t* n, uint64_t* k) {
            return graph_lite_label_propagation(g, f, rounds, i, l, c, n, k);
        });
}

std::vector<float> pagerank(const graph_lite_graph* g, double d, uint32_t rounds,
                            const Ids& seeds = {}, const graph_lite_filter* f = nullptr,
                            Ids* ids_out = nullptr) {
    uint64_t count = 0;
    (void)graph_lite_pagerank(g, f, d, rounds, 0.0, seeds.data(), seeds.size(), nullptr, nullptr, 0,
                              &count);
    Ids ids(count);
    std::vector<float> scores(count);
    EXPECT_EQ(graph_lite_pagerank(g, f, d, rounds, 0.0, seeds.data(), seeds.size(), ids.data(),
                                  scores.data(), count, &count),
              GRAPH_LITE_OK);
    if (ids_out)
        *ids_out = ids;
    return scores;
}

// Off-thread compaction, installed by the next write (a property write adds
// no entity, so the graph is left exactly compacted).
void compact(graph_lite_graph* g) {
    ASSERT_EQ(graph_lite_compact(g), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_set_int(g, GRAPH_LITE_NODE, 1, "installed", 1), GRAPH_LITE_OK);
    double debt = 1;
    ASSERT_EQ(graph_lite_compaction_debt(g, &debt), GRAPH_LITE_OK);
    ASSERT_EQ(debt, 0.0);
}

uint64_t distinct(const Ids& labels) {
    return std::set<graph_lite_id>(labels.begin(), labels.end()).size();
}

TEST(GraphLiteAlgo, ComponentsMatchReferenceOnRandomGraphs) {
    for (const uint64_t seed : {11u, 12u, 13u, 14u}) {
        GraphPtr g = random_graph(seed, 150, 220);
        for (const auto& [nodes, edges] :
             std::vector<std::pair<std::set<graph_lite_tag>, std::set<graph_lite_tag>>>{
                 {{}, {}}, {{0, 1}, {}}, {{}, {1}}, {{2}, {0}}}) {
            const FilterPtr f = make_filter(nodes, edges);
            const ref::Model model(g.get(), nodes, edges);
            const Labels s = scc(g.get(), f.get());
            EXPECT_EQ(s.ids, model.ids) << "seed " << seed;
            EXPECT_EQ(s.labels, ref::scc(model)) << "seed " << seed;
            EXPECT_EQ(s.groups, distinct(s.labels));
            const Labels w = wcc(g.get(), f.get());
            EXPECT_EQ(w.labels, ref::wcc(model)) << "seed " << seed;
            EXPECT_EQ(w.groups, distinct(w.labels));
            const Labels l = lpa(g.get(), 10, f.get());
            EXPECT_EQ(l.labels, ref::label_propagation(model, 10)) << "seed " << seed;
            EXPECT_EQ(l.groups, distinct(l.labels));
        }
    }
}

TEST(GraphLiteAlgo, PageRankMatchesReferenceOnRandomGraphs) {
    for (const uint64_t seed : {21u, 22u, 23u}) {
        GraphPtr g = random_graph(seed, 300, 900);
        const ref::Model model(g.get());
        Ids ids;
        const std::vector<float> got = pagerank(g.get(), 0.85, 40, {}, nullptr, &ids);
        const std::vector<double> want = ref::pagerank(model, 0.85, 40);
        ASSERT_EQ(ids, model.ids);
        double sum = 0;
        for (size_t v = 0; v < want.size(); ++v) {
            EXPECT_NEAR(got[v], want[v], 1e-5) << "seed " << seed << " node " << ids[v];
            sum += static_cast<double>(got[v]);
        }
        EXPECT_NEAR(sum, 1.0, 1e-4);
        // Personalized on two seeds (one repeated), under an edge filter.
        const FilterPtr f = make_filter({}, {1});
        const ref::Model filtered(g.get(), {}, {1});
        const Ids seeds{model.ids[3], model.ids[7], model.ids[3]};
        const std::vector<float> personal = pagerank(g.get(), 0.6, 30, seeds, f.get());
        const std::vector<double> want_personal = ref::pagerank(
            filtered, 0.6, 30, {filtered.index.at(seeds[0]), filtered.index.at(seeds[1])});
        for (size_t v = 0; v < want_personal.size(); ++v)
            EXPECT_NEAR(personal[v], want_personal[v], 1e-5) << "seed " << seed;
    }
}

// Reach counts against a filtered BFS from each start (which bypasses the
// node filter), bounded and unbounded, both directions. 5000 nodes puts the
// unbounded count on the direction-optimizing path.
// One hub pulling 300,000 equal shares: an f32 running sum drifts by ~1e-3
// relative there; a double sum rounded once is within a few ulps.
TEST(GraphLiteAlgo, PageRankSumsManyContributionsWithoutDrift) {
    constexpr int kSources = 100000;
    GraphPtr g = make_graph();
    const graph_lite_id hub = add_node(g.get());
    for (int i = 0; i < kSources; ++i) {
        const graph_lite_id source = add_node(g.get());
        for (int k = 0; k < 3; ++k)
            (void)add_edge(g.get(), source, hub);
    }
    const uint64_t n = graph_lite_node_count(g.get());
    Ids ids(n);
    std::vector<float> scores(n);
    uint64_t count = 0;
    constexpr double kDamping = 0.5;
    ASSERT_EQ(graph_lite_pagerank(g.get(), nullptr, kDamping, 1, 0.0, nullptr, 0, ids.data(),
                                  scores.data(), n, &count),
              GRAPH_LITE_OK);
    // Round one from the uniform start: each source sends rank/3 per edge; the
    // hub is the only dangling node, so its own rank is spread by teleport.
    const double rank = 1.0 / static_cast<double>(n);
    const double share = rank / 3.0;
    const double want = (1.0 - kDamping) * rank + kDamping * (3.0 * kSources * share + rank * rank);
    const auto at = static_cast<size_t>(std::find(ids.begin(), ids.end(), hub) - ids.begin());
    ASSERT_LT(at, ids.size());
    EXPECT_NEAR(static_cast<double>(scores[at]), want, want * 4.0 / (1 << 24));
}

TEST(GraphLiteAlgo, KHopCountsMatchReference) {
    GraphPtr g = random_graph(31, 5000, 9000);
    const ref::Model all(g.get());
    std::map<graph_lite_id, graph_lite_tag> tag;
    for (const graph_lite_id id : all.ids)
        (void)graph_lite_node_tag(g.get(), id, &tag[id]);
    const FilterPtr f = make_filter({0, 1}, {});
    const Ids starts{all.ids[0], all.ids[10], all.ids[100], all.ids[4000]};
    for (const bool reverse : {false, true})
        for (const uint32_t hops : {0u, 1u, 3u, UINT32_MAX}) {
            std::vector<uint64_t> got(starts.size());
            ASSERT_EQ(
                graph_lite_k_hop_count(g.get(), f.get(),
                                       reverse ? GRAPH_LITE_WALK_REVERSE : GRAPH_LITE_WALK_FORWARD,
                                       starts.data(), starts.size(), hops, got.data()),
                GRAPH_LITE_OK);
            for (size_t i = 0; i < starts.size(); ++i) {
                // BFS over the model, admitting only tags 0 and 1 past the start.
                std::set<size_t> seen{all.index.at(starts[i])};
                std::vector<size_t> frontier{all.index.at(starts[i])};
                for (uint64_t depth = 0; depth < hops && !frontier.empty(); ++depth) {
                    std::vector<size_t> next;
                    for (const size_t u : frontier)
                        for (const size_t w : reverse ? all.in[u] : all.out[u])
                            if (tag[all.ids[w]] != 2 && seen.insert(w).second)
                                next.push_back(w);
                    frontier = next;
                }
                EXPECT_EQ(got[i], seen.size() - 1)
                    << "start " << starts[i] << " hops " << hops << " reverse " << reverse;
            }
        }
}

// Hand-built shapes with known answers.
TEST(GraphLiteAlgo, Fixtures) {
    GraphPtr g = make_graph();
    Ids n;
    for (size_t i = 0; i < 10; ++i)
        n.push_back(add_node(g.get()));
    for (size_t i = 0; i < 4; ++i) // cycle n0 -> n1 -> n2 -> n3 -> n0
        (void)add_edge(g.get(), n[i], n[(i + 1) % 4]);
    for (size_t i = 5; i < 9; ++i) // star: n4 -> n5..n8
        (void)add_edge(g.get(), n[4], n[i]);
    (void)add_edge(g.get(), n[9], n[9]); // self-loop, alone
    (void)add_edge(g.get(), n[9], n[9]);

    const Labels s = scc(g.get());
    EXPECT_EQ(s.groups, 7u); // the cycle, the star's five, n9
    for (size_t i = 0; i < 4; ++i)
        EXPECT_EQ(s.labels[i], n[0]);
    for (size_t i = 4; i < 10; ++i)
        EXPECT_EQ(s.labels[i], n[i]);
    const Labels w = wcc(g.get());
    EXPECT_EQ(w.groups, 3u);
    EXPECT_EQ(w.labels, (Ids{n[0], n[0], n[0], n[0], n[4], n[4], n[4], n[4], n[4], n[9]}));
    const Labels l = lpa(g.get(), 20);
    EXPECT_EQ(l.labels[9], n[9]);
    for (size_t i = 5; i < 9; ++i)
        EXPECT_EQ(l.labels[i], l.labels[4]) << "a star is one community";

    // Parallel edges carry weight: two edges to b, one to c.
    GraphPtr p = make_graph();
    const graph_lite_id a = add_node(p.get()), b = add_node(p.get()), c = add_node(p.get());
    (void)add_edge(p.get(), a, b);
    (void)add_edge(p.get(), a, b);
    (void)add_edge(p.get(), a, c);
    const std::vector<float> pr = pagerank(p.get(), 0.85, 50);
    EXPECT_GT(pr[1], pr[2]);
    const std::vector<double> want = ref::pagerank(ref::Model(p.get()), 0.85, 50);
    for (size_t v = 0; v < 3; ++v)
        EXPECT_NEAR(pr[v], want[v], 1e-6);
}

// One logical graph — same ids, same edges — in four storage states: an
// overlay over a base with no tombstones, late ids (a batch slotting node or
// edge ids reserved before the base's), and freshly compacted. Each state takes its own
// copy path into the algorithms; none may change an answer by a single bit.
TEST(GraphLiteAlgo, StorageStateNeverChangesAnAnswer) {
    constexpr uint64_t kHalf = 400; // ordinals below it are the late half
    std::mt19937_64 rng(51);
    // Edges as node ordinals, in id order: 2000 within the high half (the late
    // graph's base), then 600 from the low half (its late batch, small enough
    // against that base to land in the overlay rather than rebuild it).
    std::vector<std::pair<uint64_t, uint64_t>> edges;
    for (int i = 0; i < 2000; ++i)
        edges.emplace_back(kHalf + rng() % kHalf, kHalf + rng() % kHalf);
    const size_t high = edges.size();
    for (int i = 0; i < 600; ++i)
        edges.emplace_back(rng() % kHalf, rng() % (2 * kHalf));

    const auto per_call = [&](bool compact_halfway) {
        GraphPtr g = make_graph();
        Ids nodes;
        for (uint64_t i = 0; i < 2 * kHalf; ++i)
            nodes.push_back(add_node(g.get(), i % 3));
        for (size_t i = 0; i < edges.size(); ++i) {
            if (compact_halfway && i == edges.size() / 2)
                compact(g.get());
            (void)add_edge(g.get(), nodes[edges[i].first], nodes[edges[i].second]);
        }
        return g;
    };
    GraphPtr overlay = per_call(true);
    GraphPtr compacted = per_call(false);
    compact(compacted.get());

    GraphPtr late = make_graph();
    graph_lite_id low = 0, top = 0, first_edge = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(late.get(), kHalf, &low), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_node_ids(late.get(), kHalf, &top), GRAPH_LITE_OK);
    ASSERT_EQ(top, low + kHalf);
    ASSERT_EQ(graph_lite_reserve_edge_ids(late.get(), edges.size(), &first_edge), GRAPH_LITE_OK);
    const auto apply = [&](uint64_t first_ordinal, size_t edge_begin, size_t edge_end) {
        graph_lite_batch* raw = nullptr;
        ASSERT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
        for (uint64_t i = first_ordinal; i < first_ordinal + kHalf; ++i)
            ASSERT_EQ(graph_lite_batch_add_node(raw, low + i, i % 3), GRAPH_LITE_OK);
        for (size_t i = edge_begin; i < edge_end; ++i)
            ASSERT_EQ(graph_lite_batch_add_edge(raw, first_edge + i, low + edges[i].first,
                                                low + edges[i].second, 0),
                      GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_batch_apply(late.get(), raw, nullptr), GRAPH_LITE_OK);
        graph_lite_batch_destroy(raw);
    };
    apply(kHalf, 0, high);        // onto the empty graph: a bulk-built base
    apply(0, high, edges.size()); // smaller than that base: late overlay slots
    double debt = 0;
    ASSERT_EQ(graph_lite_compaction_debt(late.get(), &debt), GRAPH_LITE_OK);
    ASSERT_GT(debt, 0.0) << "the late batch must land in the overlay, not a new base";

    // Late edges: the second half of the edge ids applied before the first, so
    // an incoming list holds its edges out of id order until the next compaction.
    GraphPtr late_edges = make_graph();
    ASSERT_EQ(graph_lite_reserve_node_ids(late_edges.get(), 2 * kHalf, &low), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(late_edges.get(), edges.size(), &first_edge),
              GRAPH_LITE_OK);
    const size_t early = edges.size() / 4;
    for (const bool second : {false, true}) {
        graph_lite_batch* raw = nullptr;
        ASSERT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
        for (uint64_t i = 0; !second && i < 2 * kHalf; ++i)
            ASSERT_EQ(graph_lite_batch_add_node(raw, low + i, i % 3), GRAPH_LITE_OK);
        for (size_t i = second ? 0 : early; i < (second ? early : edges.size()); ++i)
            ASSERT_EQ(graph_lite_batch_add_edge(raw, first_edge + i, low + edges[i].first,
                                                low + edges[i].second, 0),
                      GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_batch_apply(late_edges.get(), raw, nullptr), GRAPH_LITE_OK);
        graph_lite_batch_destroy(raw);
    }
    ASSERT_EQ(graph_lite_compaction_debt(late_edges.get(), &debt), GRAPH_LITE_OK);
    ASSERT_GT(debt, 0.0) << "the late edges must land in the overlay";

    const ref::Model model(compacted.get());
    const std::vector<float> want_rank = pagerank(compacted.get(), 0.85, 30);
    const std::vector<double> reference = ref::pagerank(model, 0.85, 30);
    for (size_t v = 0; v < reference.size(); ++v)
        ASSERT_NEAR(want_rank[v], reference[v], 1e-6);
    for (const graph_lite_graph* g : {overlay.get(), late.get(), late_edges.get()}) {
        Ids ids;
        const std::vector<float> rank = pagerank(g, 0.85, 30, {}, nullptr, &ids);
        EXPECT_EQ(ids, model.ids);
        EXPECT_EQ(rank, want_rank) << "PageRank differs in at least one bit";
        EXPECT_EQ(scc(g).labels, ref::scc(model));
        EXPECT_EQ(wcc(g).labels, ref::wcc(model));
        EXPECT_EQ(lpa(g, 10).labels, ref::label_propagation(model, 10));
    }
}

TEST(GraphLiteAlgo, BufferConventionAndArguments) {
    GraphPtr g = random_graph(41, 50, 80);
    const uint64_t n = graph_lite_node_count(g.get());
    uint64_t count = 0;
    EXPECT_EQ(graph_lite_wcc(g.get(), nullptr, nullptr, nullptr, 0, &count, nullptr),
              GRAPH_LITE_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(count, n);
    Ids ids(n), labels(n);
    EXPECT_EQ(graph_lite_wcc(g.get(), nullptr, ids.data(), labels.data(), n - 1, &count, nullptr),
              GRAPH_LITE_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(graph_lite_wcc(g.get(), nullptr, nullptr, labels.data(), n, &count, nullptr),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_scc(nullptr, nullptr, nullptr, nullptr, 0, &count, nullptr),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_label_propagation(g.get(), nullptr, 3, ids.data(), labels.data(), n,
                                           nullptr, nullptr),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    std::vector<float> scores(n);
    for (const double bad : {-0.1, 1.0, std::nan("")})
        EXPECT_EQ(graph_lite_pagerank(g.get(), nullptr, bad, 10, 0, nullptr, 0, ids.data(),
                                      scores.data(), n, &count),
                  GRAPH_LITE_ERR_INVALID_ARGUMENT);
    const graph_lite_id missing = 999999;
    EXPECT_EQ(graph_lite_pagerank(g.get(), nullptr, 0.85, 10, 0, &missing, 1, ids.data(),
                                  scores.data(), n, &count),
              GRAPH_LITE_ERR_NOT_FOUND);
    uint64_t reach = 0;
    EXPECT_EQ(
        graph_lite_k_hop_count(g.get(), nullptr, GRAPH_LITE_WALK_FORWARD, &missing, 1, 2, &reach),
        GRAPH_LITE_ERR_NOT_FOUND);
    EXPECT_EQ(graph_lite_k_hop_count(g.get(), nullptr, static_cast<graph_lite_walk_direction>(5),
                                     &missing, 1, 2, &reach),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    // An empty graph has an empty answer, not an error.
    GraphPtr empty = make_graph();
    EXPECT_EQ(graph_lite_scc(empty.get(), nullptr, nullptr, nullptr, 0, &count, nullptr),
              GRAPH_LITE_OK);
    EXPECT_EQ(count, 0u);
    EXPECT_EQ(graph_lite_pagerank(empty.get(), nullptr, 0.85, 10, 0, nullptr, 0, nullptr, nullptr,
                                  0, &count),
              GRAPH_LITE_OK);
}

} // namespace
