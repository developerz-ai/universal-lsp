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

#include <cstddef>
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
           const std::function<graph_lite_status(graph_lite_graph*)>& call, bool retry = false) {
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
        if (retry) {
            ASSERT_EQ(call(g.get()), GRAPH_LITE_OK) << what << " retry at " << k;
            ASSERT_EQ(dump(g.get(), kKeys), want) << what << " retry at " << k;
        }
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

TEST(GraphLiteBatchAlloc, ConsecutiveFreshRunsPreserveReservationsOnRefusal) {
    graph_lite_batch* raw = nullptr;
    ASSERT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
    BatchPtr batch(raw);
    ASSERT_EQ(graph_lite_batch_add_node(batch.get(), 1, 2), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_node(batch.get(), 2, 3), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(batch.get(), 1, 1, 2, 4), GRAPH_LITE_OK);
    sweep(
        "consecutive fresh runs",
        [] {
            auto graph = make_graph();
            graph_lite_id first = 0;
            EXPECT_EQ(graph_lite_reserve_node_ids(graph.get(), 2, &first), GRAPH_LITE_OK);
            EXPECT_EQ(first, 1U);
            EXPECT_EQ(graph_lite_reserve_edge_ids(graph.get(), 1, &first), GRAPH_LITE_OK);
            EXPECT_EQ(first, 1U);
            return graph;
        },
        [&](graph_lite_graph* graph) {
            return graph_lite_batch_apply(graph, batch.get(), nullptr);
        },
        true);
}

TEST(GraphLiteBatchAlloc, ConsecutiveApplyKeepsBothSidesOfTheReservation) {
    auto graph = make_graph();
    graph_lite_id first = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(graph.get(), 5, &first), GRAPH_LITE_OK);
    ASSERT_EQ(first, 1U);
    ASSERT_EQ(graph_lite_reserve_edge_ids(graph.get(), 3, &first), GRAPH_LITE_OK);
    ASSERT_EQ(first, 1U);
    graph_lite_batch* raw = nullptr;
    ASSERT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
    const BatchPtr crossing(raw);
    ASSERT_EQ(graph_lite_batch_add_node(crossing.get(), 4, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_node(crossing.get(), 5, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(crossing.get(), 2, 4, 5, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_node(crossing.get(), 6, 0), GRAPH_LITE_OK);
    uint64_t error = 99;
    EXPECT_EQ(graph_lite_batch_apply(graph.get(), crossing.get(), &error),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(error, 3U);
    EXPECT_EQ(graph_lite_node_count(graph.get()), 0U);
    EXPECT_EQ(graph_lite_edge_count(graph.get()), 0U);

    ASSERT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
    const BatchPtr middle(raw);
    ASSERT_EQ(graph_lite_batch_add_node(middle.get(), 2, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_node(middle.get(), 3, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(middle.get(), 2, 2, 3, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_apply(graph.get(), middle.get(), nullptr), GRAPH_LITE_OK);
    error = 99;
    EXPECT_EQ(graph_lite_batch_apply(graph.get(), middle.get(), &error),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(error, 0U);

    ASSERT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
    const BatchPtr sides(raw);
    for (const auto id : {1U, 4U, 5U})
        ASSERT_EQ(graph_lite_batch_add_node(sides.get(), id, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(sides.get(), 1, 1, 2, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(sides.get(), 3, 4, 5, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_apply(graph.get(), sides.get(), nullptr), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_node_count(graph.get()), 5U);
    EXPECT_EQ(graph_lite_edge_count(graph.get()), 3U);
}

// A refused compaction leaves the graph as it was; a refused install at the
// next write discards the compaction and still runs the write.
TEST(GraphLiteBatchAlloc, CompactAndInstallSurviveRefusal) {
    sweep(
        "compact", [] { return make_base(300); },
        [](graph_lite_graph* g) { return graph_lite_compact(g); });
    // The debt a landed install leaves, from the same steps with no refusal: a
    // discarded install leaves a different one (other base, more tombstones),
    // however small both are.
    const auto steps = [](graph_lite_graph* g) {
        EXPECT_EQ(graph_lite_remove_node(g, 10), GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_compact(g), GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_remove_node(g, 20), GRAPH_LITE_OK); // installs, then removes
        EXPECT_EQ(graph_lite_compact(g), GRAPH_LITE_OK);
    };
    double installed = -1;
    {
        GraphPtr g = make_base(300);
        steps(g.get());
        graph_lite_id id = 0;
        ASSERT_EQ(graph_lite_add_node(g.get(), 3, &id), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_compaction_debt(g.get(), &installed), GRAPH_LITE_OK);
    }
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
            if (debt == installed)
                return; // the install itself went through
        }
    }
    FAIL() << "the install never succeeded";
}

template <typename Fn>
size_t bytes_of(Fn&& fn) {
    const AllocProbe::Tally tally;
    fn();
    return tally.total();
}

BatchPtr new_batch() {
    graph_lite_batch* raw = nullptr;
    EXPECT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
    return BatchPtr(raw);
}

// A batch that consumes no id leaves the reservations as they are: no copy of
// ranges a fragmented reservation has split into thousands.
TEST(GraphLiteBatchAlloc, PropertyOnlyBatchDoesNotCopyReservations) {
    GraphPtr g = make_base(300);
    graph_lite_id first = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 100000, &first), GRAPH_LITE_OK);
    BatchPtr alternate = new_batch();
    for (graph_lite_id k = 0; k < 100000; k += 2)
        ASSERT_EQ(graph_lite_batch_add_node(alternate.get(), first + k, 1), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_apply(g.get(), alternate.get(), nullptr), GRAPH_LITE_OK);
    BatchPtr props = new_batch();
    ASSERT_EQ(graph_lite_batch_set_int(props.get(), GRAPH_LITE_NODE, 1, "k1", 7), GRAPH_LITE_OK);
    graph_lite_status status = GRAPH_LITE_ERR_IO;
    const size_t bytes =
        bytes_of([&] { status = graph_lite_batch_apply(g.get(), props.get(), nullptr); });
    ASSERT_EQ(status, GRAPH_LITE_OK);
    EXPECT_LT(bytes, 64U * 1024) << "50,000 ranges are 800 KB";
}

// String writes take their references in one reservation, not one per write:
// growing by one each time copies O(n^2) handles.
TEST(GraphLiteBatchAlloc, StringWritesReserveOnce) {
    GraphPtr g = make_base(300);
    constexpr int kWrites = 20000;
    BatchPtr b = new_batch();
    for (int i = 0; i < kWrites; ++i)
        ASSERT_EQ(graph_lite_batch_set_string(b.get(), GRAPH_LITE_NODE,
                                              static_cast<graph_lite_id>(1 + i % 300), "k2",
                                              std::to_string(i).c_str()),
                  GRAPH_LITE_OK);
    graph_lite_status status = GRAPH_LITE_ERR_IO;
    const size_t bytes =
        bytes_of([&] { status = graph_lite_batch_apply(g.get(), b.get(), nullptr); });
    ASSERT_EQ(status, GRAPH_LITE_OK);
    EXPECT_LT(bytes, 32U * 1024 * 1024) << "one-by-one growth requests ~1.6 GB here";
}

// Overwriting one owner many times populates one owner: the column stays
// sparse instead of going dense over every node slot.
TEST(GraphLiteBatchAlloc, RepeatedWritesToOneOwnerStaySparse) {
    constexpr int kNodes = 80000;
    GraphPtr g = make_graph();
    for (int i = 0; i < kNodes; ++i)
        (void)add_node(g.get());
    // Compacted and installed first, so the apply below runs no maintenance.
    ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, 2, "other", 0), GRAPH_LITE_OK);
    double debt = 1;
    ASSERT_EQ(graph_lite_compaction_debt(g.get(), &debt), GRAPH_LITE_OK);
    ASSERT_EQ(debt, 0.0);
    BatchPtr b = new_batch();
    for (int i = 0; i < kNodes / 8; ++i)
        ASSERT_EQ(graph_lite_batch_set_int(b.get(), GRAPH_LITE_NODE, 1, "sparse", i),
                  GRAPH_LITE_OK);
    uint64_t before = 0;
    uint64_t after = 0;
    ASSERT_EQ(graph_lite_graph_memory_usage(g.get(), &before), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_apply(g.get(), b.get(), nullptr), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_graph_memory_usage(g.get(), &after), GRAPH_LITE_OK);
    EXPECT_LT(after, before + uint64_t{64} * 1024) << "a dense column over 80,000 slots is ~720 KB";
}

} // namespace
