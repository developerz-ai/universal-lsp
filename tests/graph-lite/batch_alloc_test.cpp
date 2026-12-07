// All or nothing under allocation failure: a batch refused at ANY allocation
// point of graph_lite_batch_apply leaves the graph answering exactly as
// before, on both apply paths (bulk build, overlay append with late ids and
// prepared property writes). The same holds for graph_lite_compact and for
// the install of its result at the next write. Each sweep refuses the k-th
// allocation for k = 1, 2, ... until the call succeeds.
#include "graph-lite.h"

#include "alloc_probe.hpp"
#include "graph_dump.hpp"
#include "model_test_support.h"

#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <vector>

namespace {

using graph_lite_test::AllocProbe;
using graph_lite_test::dump;

constexpr int kMaxThreshold = 2000;
const std::vector<std::string> kKeys{"k1", "k2", "fresh"};

struct BatchDeleter {
    void operator()(graph_lite_batch* b) const { graph_lite_batch_destroy(b); }
};

using BatchPtr = std::unique_ptr<graph_lite_batch, BatchDeleter>;

// A graph with a compacted base, properties in sparse and dense columns, and
// an overlay on top.
GraphPtr make_base(int nodes) {
    GraphPtr g = make_graph();
    for (int i = 0; i < nodes; ++i) {
        const graph_lite_id id = add_node(g.get(), static_cast<graph_lite_tag>(i % 3));
        EXPECT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, id, "k1", i), GRAPH_LITE_OK);
        if (i % 20 == 0) {
            EXPECT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, id, "k2", "s"),
                      GRAPH_LITE_OK);
        }
        if (i > 0)
            (void)add_edge(g.get(), id - 1, id);
    }
    EXPECT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    (void)add_node(g.get(), 9); // installs the compaction; now in the overlay
    return g;
}

// Records a batch over reserved ids: adds (one late range), edges into the
// base, removals, and property writes on old and fresh owners and keys.
BatchPtr make_batch(graph_lite_graph* g) {
    graph_lite_id late = 0, nodes = 0, edges = 0;
    EXPECT_EQ(graph_lite_reserve_node_ids(g, 3, &late), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_reserve_node_ids(g, 5, &nodes), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_reserve_edge_ids(g, 8, &edges), GRAPH_LITE_OK);
    graph_lite_batch* raw = nullptr;
    EXPECT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
    BatchPtr b(raw);
    for (graph_lite_id k = 0; k < 5; ++k) {
        EXPECT_EQ(graph_lite_batch_add_node(b.get(), nodes + k, 40 + k), GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_batch_add_edge(b.get(), edges + k, 1 + k, nodes + k, 5),
                  GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_batch_set_string(b.get(), GRAPH_LITE_NODE, nodes + k, "fresh", "v"),
                  GRAPH_LITE_OK);
    }
    for (graph_lite_id k = 0; k < 3; ++k) {
        EXPECT_EQ(graph_lite_batch_add_node(b.get(), late + k, 77), GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_batch_add_edge(b.get(), edges + 5 + k, late + k, 2, 6), GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_batch_set_int(b.get(), GRAPH_LITE_EDGE, edges + 5 + k, "k1", 3),
                  GRAPH_LITE_OK);
    }
    EXPECT_EQ(graph_lite_batch_remove_node(b.get(), 3), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_batch_remove_edge(b.get(), edges + 1), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_batch_set_double(b.get(), GRAPH_LITE_NODE, 1, "k2", 2.5), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_batch_set_bool(b.get(), GRAPH_LITE_NODE, 4, "k1", 1), GRAPH_LITE_OK);
    return b;
}

// Refuses the k-th allocation of `call` on a fresh graph from `setup`, for
// every k until the call succeeds; refused calls must leave `dump` as it was.
void sweep(const char* what, const std::function<GraphPtr()>& setup,
           const std::function<graph_lite_status(graph_lite_graph*)>& call) {
    std::string want;
    {
        GraphPtr g = setup();
        ASSERT_EQ(call(g.get()), GRAPH_LITE_OK) << what;
        want = dump(g.get(), kKeys);
    }
    for (int k = 1; k < kMaxThreshold; ++k) {
        GraphPtr g = setup();
        const std::string before = dump(g.get(), kKeys);
        graph_lite_status status = GRAPH_LITE_OK;
        {
            AllocProbe::Scope scope(k);
            status = call(g.get());
        }
        if (status == GRAPH_LITE_OK) {
            EXPECT_EQ(dump(g.get(), kKeys), want) << what << " threshold " << k;
            EXPECT_GT(k, 10) << what << ": too few allocations swept to mean anything";
            return;
        }
        ASSERT_EQ(status, GRAPH_LITE_ERR_OUT_OF_MEMORY) << what << " threshold " << k;
        ASSERT_EQ(dump(g.get(), kKeys), before) << what << " threshold " << k;
    }
    FAIL() << what << " never succeeded within " << kMaxThreshold << " allocations";
}

TEST(GraphLiteBatchAlloc, OverlayApplyIsAllOrNothing) {
    BatchPtr batch;
    sweep(
        "overlay apply",
        [&] {
            GraphPtr g = make_base(400);
            batch = make_batch(g.get());
            return g;
        },
        [&](graph_lite_graph* g) { return graph_lite_batch_apply(g, batch.get(), nullptr); });
}

TEST(GraphLiteBatchAlloc, BulkApplyIsAllOrNothing) {
    BatchPtr batch;
    sweep(
        "bulk apply",
        [&] {
            GraphPtr g = make_base(6); // smaller than the batch: bulk path
            batch = make_batch(g.get());
            return g;
        },
        [&](graph_lite_graph* g) { return graph_lite_batch_apply(g, batch.get(), nullptr); });
}

// A refused compaction leaves the graph as it was; a refused install at the
// next write discards the compaction and still runs the write.
TEST(GraphLiteBatchAlloc, CompactAndInstallSurviveRefusal) {
    sweep(
        "compact", [] { return make_base(300); },
        [](graph_lite_graph* g) { return graph_lite_compact(g); });
    for (int k = 1; k < kMaxThreshold; ++k) {
        GraphPtr g = make_base(300);
        ASSERT_EQ(graph_lite_remove_node(g.get(), 10), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_remove_node(g.get(), 20), GRAPH_LITE_OK); // installs, then removes
        GraphPtr reference = make_base(300);
        ASSERT_EQ(graph_lite_remove_node(reference.get(), 10), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
        graph_lite_id id = 0;
        graph_lite_status status = GRAPH_LITE_OK;
        {
            AllocProbe::Scope scope(k);
            status = graph_lite_add_node(g.get(), 3, &id); // installs under refusal
        }
        ASSERT_EQ(graph_lite_remove_node(reference.get(), 20), GRAPH_LITE_OK);
        if (status == GRAPH_LITE_OK) {
            (void)add_node(reference.get(), 3);
        } else {
            ASSERT_EQ(status, GRAPH_LITE_ERR_OUT_OF_MEMORY);
        }
        ASSERT_EQ(dump(g.get(), kKeys), dump(reference.get(), kKeys)) << "threshold " << k;
        if (status == GRAPH_LITE_OK) {
            double debt = 1;
            ASSERT_EQ(graph_lite_compaction_debt(g.get(), &debt), GRAPH_LITE_OK);
            if (debt < 0.01)
                return; // the install itself went through
        }
    }
    FAIL() << "the install never succeeded";
}

} // namespace
