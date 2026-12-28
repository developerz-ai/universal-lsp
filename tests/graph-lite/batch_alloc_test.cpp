// All or nothing under allocation failure: a batch refused at ANY allocation
// point of graph_lite_batch_apply leaves the graph answering exactly as
// before, on both apply paths (bulk build, overlay append with late ids and
// prepared property writes). The same holds for graph_lite_compact and for
// the install of its result at the next write. Each sweep refuses the k-th
// allocation for k = 1, 2, ... until the call succeeds.
#include "graph-lite.h"

#include "alloc_probe.hpp"
#include "base_segment.hpp"
#include "graph_dump.hpp"
#include "model_test_support.h"
#include "store.hpp" // kMaxSlots

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numeric>
#include <string>
#include <utility>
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
// every k until the call succeeds; refused calls must leave `dump` as it was,
// and the graph able to do the same call again with the same result.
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
        const uint64_t texts = g->properties.text_references();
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
        ASSERT_EQ(g->properties.text_references(), texts) << what << " keeps a text, " << k;
        ASSERT_EQ(call(g.get()), GRAPH_LITE_OK) << what << " made again after " << k;
        ASSERT_EQ(dump(g.get(), kKeys), want) << what << " made again after " << k;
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

// The usual bulk load — adds only, ids in order, onto an empty graph — records
// each edge once and hands those rows to the new base: 25 bytes of rows, 24 of
// derived arrays an edge. A second copy of the rows would show here.
TEST(GraphLiteBatchAlloc, BulkLoadKeepsOneCopyOfItsRows) {
    constexpr uint64_t kNodes = 1000;
    constexpr uint64_t kEdges = 100000;
    GraphPtr g = make_graph();
    graph_lite_id node = 0;
    graph_lite_id edge = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), kNodes, &node), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), kEdges, &edge), GRAPH_LITE_OK);
    BatchPtr b = new_batch();
    for (uint64_t k = 0; k < kNodes; ++k)
        ASSERT_EQ(graph_lite_batch_add_node(b.get(), node + k, 1), GRAPH_LITE_OK);
    for (uint64_t k = 0; k < kEdges; ++k)
        ASSERT_EQ(graph_lite_batch_add_edge(b.get(), edge + k, node + k % kNodes,
                                            node + k * 7 % kNodes, k % 4),
                  GRAPH_LITE_OK);
    graph_lite_status status = GRAPH_LITE_ERR_IO;
    const size_t bytes =
        bytes_of([&] { status = graph_lite_batch_apply(g.get(), b.get(), nullptr); });
    ASSERT_EQ(status, GRAPH_LITE_OK);
    EXPECT_LT(bytes, 56 * kEdges);
}

// Over enough nodes the base is built in blocks. Straight to the builder, whose
// result is 20 bytes an edge beside the rows it is given: a direction may take 2
// more and one block's copy, never a third copy of every edge (12). Bytes
// requested in all bound the peak from above. One direction is a single hub, a
// block too big to copy, the other is even; slices list edges ascending in both.
TEST(GraphLiteBatchAlloc, BlockedBuildScratchIsBounded) {
    using namespace graph_lite::internal;
    constexpr uint32_t kNodes = 70000;
    constexpr uint32_t kEdges = 2000000;
    SegmentRows rows;
    rows.node_ids.resize(kNodes);
    std::iota(rows.node_ids.begin(), rows.node_ids.end(), uint64_t{1});
    rows.node_tags.assign(kNodes, 0);
    rows.edge_ids.resize(kEdges);
    std::iota(rows.edge_ids.begin(), rows.edge_ids.end(), uint64_t{1});
    rows.edge_from.assign(kEdges, 7);
    rows.edge_to.resize(kEdges);
    for (uint32_t e = 0; e < kEdges; ++e)
        rows.edge_to[e] = static_cast<uint32_t>(uint64_t{e} * 7919 % kNodes);
    rows.edge_tags.assign(kEdges, 0);
    BaseSegment base;
    const size_t bytes = bytes_of([&] { base = build_base_segment(std::move(rows), 1, 1); });
    EXPECT_LT(bytes, size_t{24} * kEdges + size_t{64} * kNodes + (size_t{12} << 20));

    ASSERT_EQ(base.out_off[8] - base.out_off[7], kEdges);
    size_t wrong = 0;
    for (uint32_t e = 0; e < kEdges; ++e) // the hub's slice is the edges themselves, in order
        wrong += base.out_edge[e] != e || base.out_nbr[e] != uint64_t{e} * 7919 % kNodes;
    EXPECT_EQ(wrong, 0U);
    for (uint32_t v = 0; v < kNodes; ++v)
        for (uint64_t i = base.in_off[v]; i < base.in_off[v + 1]; ++i)
            wrong += base.edge_to[base.in_edge[i]] != v || base.in_nbr[i] != 7 ||
                     (i > base.in_off[v] && base.in_edge[i - 1] >= base.in_edge[i]);
    EXPECT_EQ(wrong, 0U);
}

// Lowers the dense-slot limit for one scope: the real one takes billions.
class SlotLimit {
public:
    explicit SlotLimit(uint32_t limit)
        : real_(std::exchange(graph_lite::internal::kMaxSlots, limit)) {}

    ~SlotLimit() { graph_lite::internal::kMaxSlots = real_; }

    SlotLimit(const SlotLimit&) = delete;
    SlotLimit& operator=(const SlotLimit&) = delete;

private:
    uint32_t real_;
};

// What a batch removes makes room for what it adds: the limit counts the
// entities the result holds. `add` fresh nodes and edges against a compacted
// base of 800 of each, 700 of which go: above the limit of 1000 slots together,
// below it once applied. Compared with the same operations one call at a time
// under the real limit.
TEST(GraphLiteBatchAlloc, SlotLimitCountsSurvivorsNotRemovals) {
    constexpr uint64_t kBase = 800;
    constexpr uint64_t kGone = 700;
    const auto base = [] {
        GraphPtr g = make_graph();
        for (uint64_t k = 0; k < kBase; ++k)
            (void)add_node(g.get(), k % 3);
        for (uint64_t k = 0; k < kBase; ++k)
            (void)add_edge(g.get(), 1 + k, 1 + (k * 7) % kBase, k % 2);
        EXPECT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, kBase, "k1", 1), GRAPH_LITE_OK);
        return g;
    };
    for (const uint64_t add : {uint64_t{850}, uint64_t{300}}) { // more than the base, and less
        SCOPED_TRACE(add);
        GraphPtr direct = base();
        GraphPtr batched = base();
        graph_lite_id node = 0;
        graph_lite_id edge = 0;
        ASSERT_EQ(graph_lite_reserve_node_ids(batched.get(), add, &node), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_reserve_edge_ids(batched.get(), add, &edge), GRAPH_LITE_OK);
        BatchPtr b = new_batch();
        for (graph_lite_id id = 1; id <= kGone; ++id) {
            ASSERT_EQ(graph_lite_remove_node(direct.get(), id), GRAPH_LITE_OK);
            ASSERT_EQ(graph_lite_batch_remove_node(b.get(), id), GRAPH_LITE_OK);
        }
        for (uint64_t k = 0; k < add; ++k) {
            ASSERT_EQ(add_node(direct.get(), 9), node + k);
            ASSERT_EQ(graph_lite_batch_add_node(b.get(), node + k, 9), GRAPH_LITE_OK);
        }
        for (uint64_t k = 0; k < add; ++k) { // old to fresh, and fresh to fresh
            const graph_lite_id from = k % 2 == 0 ? kGone + 1 + k % (kBase - kGone) : node + k;
            const graph_lite_id to = node + (k * 3) % add;
            ASSERT_EQ(add_edge(direct.get(), from, to, 5), edge + k);
            ASSERT_EQ(graph_lite_batch_add_edge(b.get(), edge + k, from, to, 5), GRAPH_LITE_OK);
        }
        for (const graph_lite_id id : {node, node + add - 1, graph_lite_id{kBase}}) {
            ASSERT_EQ(graph_lite_set_int(direct.get(), GRAPH_LITE_NODE, id, "k2", 4),
                      GRAPH_LITE_OK);
            ASSERT_EQ(graph_lite_batch_set_int(b.get(), GRAPH_LITE_NODE, id, "k2", 4),
                      GRAPH_LITE_OK);
        }
        ASSERT_EQ(graph_lite_remove_edge(direct.get(), edge + 1), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_batch_remove_edge(b.get(), edge + 1), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_set_int(direct.get(), GRAPH_LITE_EDGE, edge + 2, "k2", 6),
                  GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_batch_set_int(b.get(), GRAPH_LITE_EDGE, edge + 2, "k2", 6),
                  GRAPH_LITE_OK);
        {
            const SlotLimit limit(1000);
            ASSERT_EQ(graph_lite_batch_apply(batched.get(), b.get(), nullptr), GRAPH_LITE_OK);
        }
        EXPECT_EQ(dump(batched.get(), kKeys), dump(direct.get(), kKeys));
    }
}

// Past the limit even so, the batch is refused whole.
TEST(GraphLiteBatchAlloc, SurvivorsPastTheSlotLimitAreRefused) {
    GraphPtr g = make_base(400);
    const std::string before = dump(g.get(), kKeys);
    graph_lite_id node = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 700, &node), GRAPH_LITE_OK);
    BatchPtr b = new_batch();
    for (uint64_t k = 0; k < 700; ++k)
        ASSERT_EQ(graph_lite_batch_add_node(b.get(), node + k, 1), GRAPH_LITE_OK);
    {
        const SlotLimit limit(1000);
        EXPECT_EQ(graph_lite_batch_apply(g.get(), b.get(), nullptr), GRAPH_LITE_ERR_OUT_OF_MEMORY);
    }
    EXPECT_EQ(dump(g.get(), kKeys), before);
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
