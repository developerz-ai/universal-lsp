// graph-lite/algo.h under the allocator: a refusal at any allocation point is
// OUT_OF_MEMORY with every output untouched, and the cost of an answer follows
// the answer — a size query, zero starts or isolated starts never pay for a
// graph-sized table. Its own binary: alloc_probe.hpp overrides operator new
// process-wide.
#include "graph-lite.h"

#include "alloc_probe.hpp"
#include "model_test_support.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace {

using graph_lite_test::AllocProbe;

constexpr int kMaxThreshold = 256;
constexpr graph_lite_id kSentinel = 0xABABABABABABABABULL;
constexpr uint64_t kCountSentinel = 0xCDCDCDCDCDCDCDCDULL;

// A small graph with an overlay and a tombstone, so every algorithm copies.
GraphPtr small_graph() {
    GraphPtr g = make_graph();
    Ids nodes;
    for (int i = 0; i < 12; ++i)
        nodes.push_back(add_node(g.get(), static_cast<graph_lite_tag>(i % 2)));
    for (int i = 0; i < 12; ++i)
        (void)add_edge(g.get(), nodes[static_cast<size_t>(i)],
                       nodes[static_cast<size_t>((i * 5 + 1) % 12)]);
    EXPECT_EQ(graph_lite_remove_node(g.get(), nodes[3]), GRAPH_LITE_OK);
    return g;
}

// Per-node outputs: ids plus one 8-byte value per node.
using Call = std::function<graph_lite_status(graph_lite_id* ids, void* values, uint64_t capacity,
                                             uint64_t* out_count)>;

// Sweeps every allocation point: each refusal is OOM with ids, values and the
// count exactly as they were; the sweep must reach a threshold that succeeds.
void expect_oom_writes_nothing(const Call& call, uint64_t n) {
    bool succeeded = false;
    for (int threshold = 1; threshold <= kMaxThreshold && !succeeded; ++threshold) {
        std::vector<graph_lite_id> ids(n, kSentinel);
        std::vector<graph_lite_id> values(n, kSentinel);
        uint64_t count = kCountSentinel;
        graph_lite_status status = GRAPH_LITE_OK;
        {
            const AllocProbe::Scope scope(threshold);
            status = call(ids.data(), values.data(), n, &count);
        }
        if (status == GRAPH_LITE_OK) {
            succeeded = true;
            EXPECT_EQ(count, n);
            continue;
        }
        ASSERT_EQ(status, GRAPH_LITE_ERR_OUT_OF_MEMORY) << "threshold " << threshold;
        EXPECT_EQ(count, kCountSentinel) << "threshold " << threshold;
        for (uint64_t i = 0; i < n; ++i) {
            EXPECT_EQ(ids[i], kSentinel) << "threshold " << threshold << " id " << i;
            EXPECT_EQ(values[i], kSentinel) << "threshold " << threshold << " value " << i;
        }
    }
    EXPECT_TRUE(succeeded) << "no threshold let the call complete";
}

TEST(GraphLiteAlgoAlloc, RefusalWritesNoOutput) {
    GraphPtr g = small_graph();
    const graph_lite_graph* graph = g.get();
    const uint64_t n = graph_lite_node_count(graph);
    expect_oom_writes_nothing(
        [&](graph_lite_id* ids, void* values, uint64_t capacity, uint64_t* count) {
            return graph_lite_label_propagation(graph, nullptr, 5, ids,
                                                static_cast<graph_lite_id*>(values), capacity,
                                                count, nullptr);
        },
        n);
    expect_oom_writes_nothing(
        [&](graph_lite_id* ids, void* values, uint64_t capacity, uint64_t* count) {
            return graph_lite_scc(graph, nullptr, ids, static_cast<graph_lite_id*>(values),
                                  capacity, count, nullptr);
        },
        n);
    expect_oom_writes_nothing(
        [&](graph_lite_id* ids, void* values, uint64_t capacity, uint64_t* count) {
            return graph_lite_wcc(graph, nullptr, ids, static_cast<graph_lite_id*>(values),
                                  capacity, count, nullptr);
        },
        n);
    expect_oom_writes_nothing( // f32 scores: the value buffer is merely oversized
        [&](graph_lite_id* ids, void* values, uint64_t capacity, uint64_t* count) {
            return graph_lite_pagerank(graph, nullptr, 0.85, 10, 0.0, nullptr, 0, ids,
                                       static_cast<float*>(values), capacity, count);
        },
        n);
}

// A missing seed is NOT_FOUND with nothing written, the count included.
TEST(GraphLiteAlgoAlloc, MissingSeedWritesNoCount) {
    GraphPtr g = small_graph();
    const uint64_t n = graph_lite_node_count(g.get());
    Ids ids(n, kSentinel);
    std::vector<float> scores(n, 0.5F);
    uint64_t count = kCountSentinel;
    const graph_lite_id missing = 999999;
    EXPECT_EQ(graph_lite_pagerank(g.get(), nullptr, 0.85, 10, 0.0, &missing, 1, ids.data(),
                                  scores.data(), n, &count),
              GRAPH_LITE_ERR_NOT_FOUND);
    EXPECT_EQ(count, kCountSentinel);
    EXPECT_EQ(ids.front(), kSentinel);
}

GraphPtr edgeless(uint64_t n) {
    GraphPtr g = make_graph();
    for (uint64_t i = 0; i < n; ++i)
        (void)add_node(g.get());
    return g;
}

template <typename Fn>
size_t bytes_of(Fn&& fn) {
    const AllocProbe::Tally tally;
    fn();
    return tally.total();
}

// Far below any table with one entry per node of the graphs below.
constexpr size_t kSmall = 4096;

TEST(GraphLiteAlgoAlloc, SizeQueryAllocatesNoNodeTables) {
    const GraphPtr g = edgeless(100000);
    uint64_t count = 0;
    graph_lite_status status = GRAPH_LITE_OK;
    const size_t bytes = bytes_of(
        [&] { status = graph_lite_wcc(g.get(), nullptr, nullptr, nullptr, 0, &count, nullptr); });
    EXPECT_EQ(status, GRAPH_LITE_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(count, 100000U);
    EXPECT_LT(bytes, kSmall);
}

TEST(GraphLiteAlgoAlloc, UnboundedReachWithoutStartsAllocatesNothingGraphSized) {
    const GraphPtr g = edgeless(100000);
    graph_lite_status status = GRAPH_LITE_ERR_IO;
    const size_t bytes = bytes_of([&] {
        status = graph_lite_k_hop_count(g.get(), nullptr, GRAPH_LITE_WALK_FORWARD, nullptr, 0,
                                        UINT32_MAX, nullptr);
    });
    EXPECT_EQ(status, GRAPH_LITE_OK);
    EXPECT_LT(bytes, kSmall);
}

// Every start isolated: the answer is all zeros, and its cost must be linear
// in the starts — not a graph-sized table per start.
TEST(GraphLiteAlgoAlloc, UnboundedReachFromIsolatedStartsIsLinear) {
    constexpr uint64_t kNodes = 8192;
    const GraphPtr g = edgeless(kNodes);
    Ids starts;
    for (graph_lite_id id = 1; id <= kNodes; ++id)
        starts.push_back(id);
    std::vector<uint64_t> counts(kNodes, 99);
    graph_lite_status status = GRAPH_LITE_ERR_IO;
    const size_t bytes = bytes_of([&] {
        status = graph_lite_k_hop_count(g.get(), nullptr, GRAPH_LITE_WALK_FORWARD, starts.data(),
                                        kNodes, UINT32_MAX, counts.data());
    });
    ASSERT_EQ(status, GRAPH_LITE_OK);
    for (const uint64_t c : counts)
        EXPECT_EQ(c, 0U);
    EXPECT_LT(bytes, 128 * kNodes); // a few u64s per node; quadratic is 8192x more
}

} // namespace

namespace {

// A graph of `n` isolated nodes, each with its own tag when `distinct_tags`.
GraphPtr tagged(uint64_t n, bool distinct_tags) {
    GraphPtr g = make_graph();
    for (uint64_t i = 0; i < n; ++i)
        (void)add_node(g.get(), distinct_tags ? i : 0);
    return g;
}

// A one-tag filter compiles to the tag, not to a table over every stored tag:
// the bytes a query allocates must not grow with the number of distinct tags.
TEST(GraphLiteAlgoAlloc, OneTagFilterCostIsIndependentOfStoredTags) {
    constexpr uint64_t kNodes = 50000;
    graph_lite_filter* raw = nullptr;
    ASSERT_EQ(graph_lite_filter_create(&raw), GRAPH_LITE_OK);
    const std::unique_ptr<graph_lite_filter, decltype(&graph_lite_filter_destroy)> filter(
        raw, &graph_lite_filter_destroy);
    ASSERT_EQ(graph_lite_filter_add_node_tag(filter.get(), 0), GRAPH_LITE_OK);
    size_t bytes[2] = {0, 0};
    for (const bool distinct : {false, true}) {
        const GraphPtr g = tagged(kNodes, distinct);
        const graph_lite_id start = 1;
        uint64_t count = 99;
        graph_lite_status status = GRAPH_LITE_ERR_IO;
        bytes[distinct ? 1 : 0] = bytes_of([&] {
            status = graph_lite_k_hop_count(g.get(), filter.get(), GRAPH_LITE_WALK_FORWARD, &start,
                                            1, 2, &count);
        });
        ASSERT_EQ(status, GRAPH_LITE_OK);
        EXPECT_EQ(count, 0U);
    }
    EXPECT_LT(bytes[1], bytes[0] + 1024) << "same query, " << kNodes << " distinct tags";
}

} // namespace

namespace {

// A walk sizes its visited table from what it discovers, not from its result
// limit: a depth-0 walk with a huge limit on a big graph stays small.
TEST(GraphLiteAlgoAlloc, WalkWithLargeLimitStartsSmall) {
    const GraphPtr g = edgeless(300000);
    (void)add_edge(g.get(), 1, 1); // a self-loop: not a dead end, so the walk builds
    graph_lite_traversal* walk = nullptr;
    graph_lite_status status = GRAPH_LITE_ERR_IO;
    const size_t bytes = bytes_of([&] {
        status = graph_lite_traversal_open(g.get(), 1, GRAPH_LITE_WALK_BREADTH_FIRST,
                                           GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, 0, 200000, &walk);
    });
    ASSERT_EQ(status, GRAPH_LITE_OK);
    graph_lite_traversal_destroy(walk);
    EXPECT_LT(bytes, 32U * 1024);
}

} // namespace
