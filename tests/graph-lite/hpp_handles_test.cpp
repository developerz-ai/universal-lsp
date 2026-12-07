// graph-lite.hpp over the concurrency and algorithm surface: RAII snapshots,
// batches, filters and cursors, and the self-sizing algorithm calls.
#include "graph-lite.hpp"

#include <gtest/gtest.h>

#include <utility>
#include <vector>

namespace {

using Ids = std::vector<graph_lite_id>;

TEST(GraphLiteHpp, BatchSnapshotCursorAndCompaction) {
    graph_lite::Graph g;
    const graph_lite_id nodes = g.reserve_node_ids(3);
    const graph_lite_id edges = g.reserve_edge_ids(3);
    graph_lite::Batch batch;
    batch.add_node(nodes, 1).add_node(nodes + 1, 1).add_node(nodes + 2, 2);
    batch.add_edge(edges, nodes, nodes + 1, 5).add_edge(edges + 1, nodes + 1, nodes, 5);
    batch.add_edge(edges + 2, nodes + 1, nodes + 2, 6);
    batch.set_string(GRAPH_LITE_NODE, nodes, "name", "a")
        .set_bool(GRAPH_LITE_EDGE, edges, "x", true);
    EXPECT_EQ(batch.size(), 8u);
    g.apply(batch);

    graph_lite::Snapshot frozen = g.snapshot();
    g.remove_node(nodes + 2);
    EXPECT_EQ(frozen.nodes(), (Ids{nodes, nodes + 1, nodes + 2}));
    EXPECT_EQ(g.nodes(), (Ids{nodes, nodes + 1}));
    EXPECT_EQ(frozen.get_string(GRAPH_LITE_NODE, nodes, "name"), "a");
    try {
        (void)frozen.add_node(1);
        ADD_FAILURE() << "a snapshot accepted a write";
    } catch (const graph_lite::Error& e) {
        EXPECT_EQ(e.status(), GRAPH_LITE_ERR_READ_ONLY);
    }

    graph_lite::Cursor cursor = g.cursor(GRAPH_LITE_CURSOR_OUT_EDGES, nodes + 1);
    graph_lite_id first = 0;
    ASSERT_TRUE(cursor.next(first));
    EXPECT_EQ(first, edges + 1);
    EXPECT_TRUE(cursor.drain().empty()); // edges + 2 died with its target

    g.compact();
    (void)g.add_node(3); // installs
    EXPECT_LT(g.compaction_debt(), 1.0);

    graph_lite::Graph moved = std::move(frozen);
    EXPECT_EQ(moved.node_count(), 3u);
}

TEST(GraphLiteHpp, AlgorithmsSizeTheirOwnBuffers) {
    graph_lite::Graph g;
    const graph_lite_id a = g.add_node(1), b = g.add_node(1), c = g.add_node(2);
    (void)g.add_edge(a, b, 1);
    (void)g.add_edge(b, a, 1);
    (void)g.add_edge(b, c, 2);
    const auto scc = graph_lite::strongly_connected(g);
    EXPECT_EQ(scc.ids, (Ids{a, b, c}));
    EXPECT_EQ(scc.values, (Ids{a, a, c}));
    EXPECT_EQ(scc.groups, 2u);
    EXPECT_EQ(graph_lite::weakly_connected(g).groups, 1u);
    const graph_lite::Filter only_ones({1}, {});
    EXPECT_EQ(graph_lite::weakly_connected(g, &only_ones).ids, (Ids{a, b}));
    EXPECT_EQ(graph_lite::label_propagation(g).ids.size(), 3u);
    const auto ranks = graph_lite::pagerank(g, {0.85, 30, 0.0, {a}, nullptr});
    ASSERT_EQ(ranks.values.size(), 3u);
    EXPECT_GT(ranks.values[0], ranks.values[2]);
    EXPECT_EQ(graph_lite::k_hop_count(g, {a, c}, 1), (std::vector<uint64_t>{1, 0}));
    const graph_lite::Filter edge_two({}, {2});
    EXPECT_EQ(g.shortest_path(b, c, GRAPH_LITE_WALK_FORWARD, edge_two), (Ids{b, c}));
}

} // namespace
