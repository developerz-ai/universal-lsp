// Read-only snapshots and embedder-driven compaction through the C ABI: a
// snapshot answers the state it froze no matter what the source does next,
// refuses every write with READ_ONLY, outlives its source, and a compaction
// handed over by graph_lite_compact changes no answer when it is installed.
#include "graph-lite.h"

#include "graph_dump.hpp"
#include "model_test_support.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using graph_lite_test::dump;

const std::vector<std::string> kKeys{"name"};

GraphPtr snapshot_of(const graph_lite_graph* g) {
    graph_lite_graph* raw = nullptr;
    EXPECT_EQ(graph_lite_snapshot(g, &raw), GRAPH_LITE_OK);
    return GraphPtr(raw);
}

GraphPtr make_sample(int nodes) {
    GraphPtr g = make_graph();
    for (int i = 0; i < nodes; ++i) {
        const graph_lite_id id = add_node(g.get(), static_cast<graph_lite_tag>(i % 4));
        EXPECT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, id, "name",
                                        ("n" + std::to_string(i)).c_str()),
                  GRAPH_LITE_OK);
        if (i > 0)
            (void)add_edge(g.get(), id, id / 2 + 1, static_cast<graph_lite_tag>(i % 2));
    }
    return g;
}

TEST(GraphLiteSnapshot, FrozenAgainstLaterWritesAndCompaction) {
    GraphPtr g = make_sample(2000);
    GraphPtr snap = snapshot_of(g.get());
    const std::string frozen = dump(g.get(), kKeys);
    EXPECT_EQ(dump(snap.get(), kKeys), frozen);

    for (graph_lite_id id = 1; id <= 300; ++id)
        ASSERT_EQ(graph_lite_remove_node(g.get(), id * 3), GRAPH_LITE_OK);
    (void)add_edge(g.get(), 1, 2);
    ASSERT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, 1, "name", "changed"), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    (void)add_node(g.get(), 1); // installs
    EXPECT_EQ(dump(snap.get(), kKeys), frozen);
    EXPECT_NE(dump(g.get(), kKeys), frozen);

    g.reset(); // the snapshot outlives its source
    EXPECT_EQ(dump(snap.get(), kKeys), frozen);
}

TEST(GraphLiteSnapshot, EveryWriteIsRefusedReadOnly) {
    GraphPtr g = make_sample(10);
    GraphPtr snap = snapshot_of(g.get());
    graph_lite_id id = 0;
    graph_lite_batch* batch = nullptr;
    ASSERT_EQ(graph_lite_batch_create(&batch), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_add_node(snap.get(), 1, &id), GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_add_edge(snap.get(), 1, 2, 1, &id), GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_remove_node(snap.get(), 1), GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_remove_edge(snap.get(), 1), GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_set_int(snap.get(), GRAPH_LITE_NODE, 1, "k", 1), GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_set_double(snap.get(), GRAPH_LITE_NODE, 1, "k", 1),
              GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_set_bool(snap.get(), GRAPH_LITE_NODE, 1, "k", 1),
              GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_set_string(snap.get(), GRAPH_LITE_NODE, 1, "k", "v"),
              GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_remove_property(snap.get(), GRAPH_LITE_NODE, 1, "name"),
              GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_batch_apply(snap.get(), batch, nullptr), GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_compact(snap.get()), GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_reserve_node_ids(snap.get(), 1, &id), GRAPH_LITE_ERR_READ_ONLY);
    EXPECT_EQ(graph_lite_reserve_edge_ids(snap.get(), 1, &id), GRAPH_LITE_ERR_READ_ONLY);
    graph_lite_batch_destroy(batch);
    EXPECT_EQ(dump(snap.get(), kKeys), dump(g.get(), kKeys));
}

// Handles are shared while nothing changed, each call is its own reference,
// and a snapshot of a snapshot is that snapshot.
TEST(GraphLiteSnapshot, ReferencesAreCountedPerCall) {
    GraphPtr g = make_sample(10);
    GraphPtr a = snapshot_of(g.get());
    GraphPtr b = snapshot_of(g.get());
    EXPECT_EQ(a.get(), b.get());
    GraphPtr c = snapshot_of(a.get());
    EXPECT_EQ(c.get(), a.get());
    (void)add_node(g.get(), 1);
    GraphPtr d = snapshot_of(g.get());
    EXPECT_NE(d.get(), a.get());
    EXPECT_EQ(graph_lite_node_count(d.get()), 11u);
    a.reset();
    b.reset();
    EXPECT_EQ(graph_lite_node_count(c.get()), 10u); // still one reference left
    EXPECT_EQ(graph_lite_snapshot(nullptr, nullptr), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_snapshot(g.get(), nullptr), GRAPH_LITE_ERR_INVALID_ARGUMENT);
}

TEST(GraphLiteSnapshot, CompactionDebtFallsOnInstall) {
    GraphPtr g = make_sample(3000);
    for (graph_lite_id id = 1; id <= 500; ++id)
        ASSERT_EQ(graph_lite_remove_node(g.get(), id * 2), GRAPH_LITE_OK);
    double before = 0;
    ASSERT_EQ(graph_lite_compaction_debt(g.get(), &before), GRAPH_LITE_OK);
    EXPECT_GT(before, 0.0);
    const std::string state = dump(g.get(), kKeys);
    ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    double pending = 0;
    ASSERT_EQ(graph_lite_compaction_debt(g.get(), &pending), GRAPH_LITE_OK);
    EXPECT_EQ(pending, before) << "nothing is installed until the next write";
    EXPECT_EQ(dump(g.get(), kKeys), state);
    // Writes between build and install are folded in.
    ASSERT_EQ(graph_lite_remove_node(g.get(), 1), GRAPH_LITE_OK);
    double after = 0;
    ASSERT_EQ(graph_lite_compaction_debt(g.get(), &after), GRAPH_LITE_OK);
    EXPECT_LT(after, 0.01);
    GraphPtr snap = snapshot_of(g.get());
    double frozen = 1;
    ASSERT_EQ(graph_lite_compaction_debt(snap.get(), &frozen), GRAPH_LITE_OK);
    EXPECT_EQ(frozen, after);
    EXPECT_EQ(graph_lite_compaction_debt(nullptr, &frozen), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_compact(nullptr), GRAPH_LITE_ERR_INVALID_ARGUMENT);
}

// A compaction overtaken by a newer base (the writer compacted on its own
// in between) is discarded, not installed over newer state.
TEST(GraphLiteSnapshot, StaleCompactionIsDiscarded) {
    GraphPtr g = make_sample(200);
    GraphPtr reference = make_sample(200);
    ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    for (int i = 0; i < 5000; ++i) { // enough adds for the writer's own compaction
        (void)add_node(g.get(), 2);
        (void)add_node(reference.get(), 2);
    }
    EXPECT_EQ(dump(g.get(), kKeys), dump(reference.get(), kKeys));
}

} // namespace
