// The hand-off between threads, driven step by step: compactions built off
// the writer's path and offered in an order threads can produce, the snapshot
// cache, and id reservations that must survive a snapshot or a save. Links the
// library's internals (coordination.hpp) to interleave what one thread cannot.
#include "graph-lite.h"

#include "coordination.hpp"
#include "graph_dump.hpp"
#include "model_test_support.h"
#include "persistence_temp_file.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using graph_lite::internal::build_pending;
using graph_lite::internal::Coordination;
using graph_lite::internal::offer_pending;
using graph_lite_test::dump;

const std::vector<std::string> kKeys{"name"};

GraphPtr sample(int nodes) {
    GraphPtr g = make_graph();
    for (int i = 0; i < nodes; ++i) {
        const graph_lite_id id = add_node(g.get(), static_cast<graph_lite_tag>(i % 3));
        if (i > 0)
            (void)add_edge(g.get(), id - 1, id);
    }
    return g;
}

Coordination& coord(GraphPtr& g) {
    return *g->coordination;
}

// The writer's base changes under a build: its compaction has installed.
void replace_base(GraphPtr& g) {
    ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    (void)add_node(g.get(), 7); // the write installs it
    ASSERT_EQ(coord(g).pending, nullptr);
}

TEST(GraphLiteCoordination, BuildOnReplacedBaseIsNotQueued) {
    GraphPtr g = sample(200);
    auto stale = build_pending(*g); // paused here, as a slow compactor would be
    replace_base(g);
    EXPECT_FALSE(offer_pending(*g, std::move(stale)));
    EXPECT_EQ(coord(g).pending, nullptr);
}

TEST(GraphLiteCoordination, OlderBuildNeverReplacesNewerOne) {
    GraphPtr g = sample(200);
    auto older = build_pending(*g);
    (void)add_node(g.get(), 1); // same base, newer state
    auto newer = build_pending(*g);
    const graph_lite_graph* newer_source = newer->source.get();
    ASSERT_TRUE(offer_pending(*g, std::move(newer)));
    EXPECT_FALSE(offer_pending(*g, std::move(older)));
    ASSERT_NE(coord(g).pending, nullptr);
    EXPECT_EQ(coord(g).pending->source.get(), newer_source);
}

// The install's own check, for a stale build that is queued anyway (one
// offered before the base changed): the write runs, the build is dropped.
TEST(GraphLiteCoordination, StaleBuildReachingInstallIsDiscarded) {
    GraphPtr g = sample(200);
    GraphPtr reference = sample(200);
    auto stale = build_pending(*g);
    replace_base(g);
    (void)add_node(reference.get(), 7);
    coord(g).pending = std::move(stale);
    (void)add_node(g.get(), 8);
    (void)add_node(reference.get(), 8);
    EXPECT_EQ(coord(g).pending, nullptr);
    EXPECT_EQ(coord(g).dropped_compactions, 0U); // refused, not failed
    EXPECT_EQ(dump(g.get(), kKeys), dump(reference.get(), kKeys));
}

// The cache keeps the last snapshot for reuse until a write makes it stale;
// from then on it must not keep that copy alive for nobody.
TEST(GraphLiteCoordination, WriteReleasesStaleSnapshotCache) {
    GraphPtr g = sample(10);
    graph_lite_graph* snap = nullptr;
    ASSERT_EQ(graph_lite_snapshot(g.get(), &snap), GRAPH_LITE_OK);
    graph_lite_graph_destroy(snap);
    EXPECT_NE(coord(g).cached, nullptr);
    (void)add_node(g.get());
    EXPECT_EQ(coord(g).cached, nullptr);
}

// A reservation is a promise that the ids are never issued again — also
// after a snapshot of the graph, or the graph itself, is saved and reloaded.
TEST(GraphLiteCoordination, ReservationsOutliveSnapshotsAndSaves) {
    GraphPtr g = sample(10);
    graph_lite_graph* early = nullptr; // cached before the reservation
    ASSERT_EQ(graph_lite_snapshot(g.get(), &early), GRAPH_LITE_OK);
    graph_lite_graph_destroy(early);
    graph_lite_id first = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 5, &first), GRAPH_LITE_OK);
    graph_lite_graph* snap = nullptr;
    ASSERT_EQ(graph_lite_snapshot(g.get(), &snap), GRAPH_LITE_OK);
    const GraphPtr frozen(snap);
    for (const graph_lite_graph* source : {static_cast<const graph_lite_graph*>(g.get()),
                                           static_cast<const graph_lite_graph*>(frozen.get())}) {
        const TempFile file("reservations");
        ASSERT_EQ(graph_lite_save(source, file.path.c_str(), nullptr), GRAPH_LITE_OK);
        graph_lite_graph* raw = nullptr;
        ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
        const GraphPtr loaded(raw);
        EXPECT_GE(add_node(loaded.get()), first + 5);
    }
}

// A handle at the reference limit refuses one more instead of wrapping the
// count (a wrapped count frees a handle still in use).
TEST(GraphLiteCoordination, SnapshotReferencesRefuseToWrap) {
    GraphPtr g = sample(10);
    graph_lite_graph* snap = nullptr;
    ASSERT_EQ(graph_lite_snapshot(g.get(), &snap), GRAPH_LITE_OK);
    const GraphPtr held(snap);
    const uint32_t refs = snap->refs.load();
    snap->refs.store(UINT32_MAX);
    graph_lite_graph* again = nullptr;
    EXPECT_EQ(graph_lite_snapshot(snap, &again), GRAPH_LITE_ERR_OUT_OF_MEMORY);    // read-only path
    EXPECT_EQ(graph_lite_snapshot(g.get(), &again), GRAPH_LITE_ERR_OUT_OF_MEMORY); // cached path
    EXPECT_EQ(again, nullptr);
    EXPECT_EQ(snap->refs.load(), UINT32_MAX);
    snap->refs.store(refs);
}

} // namespace
