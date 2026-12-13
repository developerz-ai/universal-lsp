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

// Per-node outputs: ids plus one value of type V per node, each buffer typed
// as the entry point writes it.
template <typename V>
using Call = std::function<graph_lite_status(graph_lite_id* ids, V* values, uint64_t capacity,
                                             uint64_t* out_count)>;

// Sweeps every allocation point: each refusal is OOM with ids, values and the
// count exactly as they were; the sweep must reach a threshold that succeeds.
template <typename V>
void expect_oom_writes_nothing(const Call<V>& call, uint64_t n, V sentinel) {
    bool succeeded = false;
    for (int threshold = 1; threshold <= kMaxThreshold && !succeeded; ++threshold) {
        std::vector<graph_lite_id> ids(n, kSentinel);
        std::vector<V> values(n, sentinel);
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
            EXPECT_EQ(values[i], sentinel) << "threshold " << threshold << " value " << i;
        }
    }
    EXPECT_TRUE(succeeded) << "no threshold let the call complete";
}

TEST(GraphLiteAlgoAlloc, RefusalWritesNoOutput) {
    GraphPtr g = small_graph();
    const graph_lite_graph* graph = g.get();
    const uint64_t n = graph_lite_node_count(graph);
    expect_oom_writes_nothing<graph_lite_id>(
        [&](graph_lite_id* ids, graph_lite_id* labels, uint64_t capacity, uint64_t* count) {
            return graph_lite_label_propagation(graph, nullptr, 5, ids, labels, capacity, count,
                                                nullptr);
        },
        n, kSentinel);
    expect_oom_writes_nothing<graph_lite_id>(
        [&](graph_lite_id* ids, graph_lite_id* labels, uint64_t capacity, uint64_t* count) {
            return graph_lite_scc(graph, nullptr, ids, labels, capacity, count, nullptr);
        },
        n, kSentinel);
    expect_oom_writes_nothing<graph_lite_id>(
        [&](graph_lite_id* ids, graph_lite_id* labels, uint64_t capacity, uint64_t* count) {
            return graph_lite_wcc(graph, nullptr, ids, labels, capacity, count, nullptr);
        },
        n, kSentinel);
    expect_oom_writes_nothing<float>(
        [&](graph_lite_id* ids, float* scores, uint64_t capacity, uint64_t* count) {
            return graph_lite_pagerank(graph, nullptr, 0.85, 10, 0.0, nullptr, 0, ids, scores,
                                       capacity, count);
        },
        n, -1.0F);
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

// A bulk-built graph of `n` nodes and `n` edges: the first node points at
// every node when `star`, else each node points at the next.
GraphPtr linked(uint64_t n, bool star) {
    GraphPtr g = make_graph();
    graph_lite_id node = 0;
    graph_lite_id edge = 0;
    EXPECT_EQ(graph_lite_reserve_node_ids(g.get(), n, &node), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_reserve_edge_ids(g.get(), n, &edge), GRAPH_LITE_OK);
    graph_lite_batch* raw = nullptr;
    EXPECT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
    const std::unique_ptr<graph_lite_batch, decltype(&graph_lite_batch_destroy)> batch(
        raw, &graph_lite_batch_destroy);
    for (uint64_t i = 0; i < n; ++i)
        EXPECT_EQ(graph_lite_batch_add_node(raw, node + i, 1), GRAPH_LITE_OK);
    for (uint64_t i = 0; i < n; ++i)
        EXPECT_EQ(graph_lite_batch_add_edge(raw, edge + i, star ? node : node + i,
                                            star ? node + i : node + (i + 1) % n, 1),
                  GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_batch_apply(g.get(), raw, nullptr), GRAPH_LITE_OK);
    return g;
}

// An unlimited breadth-first walk queues a u32 per node and returns a u64 id.
// Growing the queue requests at most 4.5 u32s a node in all when a vector grows
// by half (MSVC), fewer when it doubles: 18 + 8 bytes, plus the visited bitmap.
// A walk that writes a record per node it will read once takes over 60.
TEST(GraphLiteAlgoAlloc, UnlimitedBreadthFirstWalkStaysCompact) {
    constexpr uint64_t kNodes = 100000;
    for (const bool star : {false, true}) {
        const GraphPtr g = linked(kNodes, star);
        graph_lite_traversal* walk = nullptr;
        graph_lite_status status = GRAPH_LITE_ERR_IO;
        const size_t bytes = bytes_of([&] {
            status = graph_lite_traversal_open(g.get(), 1, GRAPH_LITE_WALK_BREADTH_FIRST,
                                               GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, UINT64_MAX,
                                               UINT64_MAX, &walk);
        });
        ASSERT_EQ(status, GRAPH_LITE_OK);
        graph_lite_traversal_destroy(walk);
        EXPECT_LT(bytes, 28 * kNodes) << (star ? "star" : "chain");
    }
}

// PageRank's working set on a compacted graph: the copied adjacency plus the
// ranks and the two generations of shares — no second copy of the ranks.
TEST(GraphLiteAlgoAlloc, PageRankWorkingSetIsBounded) {
    constexpr uint64_t kNodes = 100000;
    const GraphPtr g = linked(kNodes, false);
    Ids ids(kNodes);
    std::vector<float> scores(kNodes);
    uint64_t count = 0;
    graph_lite_status status = GRAPH_LITE_ERR_IO;
    const size_t bytes = bytes_of([&] {
        status = graph_lite_pagerank(g.get(), nullptr, 0.85, 3, 0.0, nullptr, 0, ids.data(),
                                     scores.data(), kNodes, &count);
    });
    ASSERT_EQ(status, GRAPH_LITE_OK);
    // ids 8, two maps 4 + 4, incoming lists 8, out-degrees 4, three double
    // arrays 24. The outgoing lists themselves are never read, so never copied.
    EXPECT_LT(bytes, 54 * kNodes);
}

// A filtered copy is sized before it is filled, by what the filter's tags hold,
// whichever direction the algorithm reads first: a list grown as it fills would
// hold two copies while it moves, and the slack after.
TEST(GraphLiteAlgoAlloc, FilteredCopyIsSizedUpFront) {
    constexpr uint64_t kNodes = 1000;
    constexpr uint64_t kEdges = 100000; // every other one admitted
    GraphPtr g = make_graph();
    graph_lite_id node = 0;
    graph_lite_id edge = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), kNodes, &node), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), kEdges, &edge), GRAPH_LITE_OK);
    {
        graph_lite_batch* raw = nullptr;
        ASSERT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
        const std::unique_ptr<graph_lite_batch, decltype(&graph_lite_batch_destroy)> batch(
            raw, &graph_lite_batch_destroy);
        for (uint64_t i = 0; i < kNodes; ++i)
            ASSERT_EQ(graph_lite_batch_add_node(raw, node + i, 1), GRAPH_LITE_OK);
        for (uint64_t i = 0; i < kEdges; ++i)
            ASSERT_EQ(graph_lite_batch_add_edge(raw, edge + i, node + i % kNodes,
                                                node + i * 7 % kNodes, i / kNodes % 2),
                      GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_batch_apply(g.get(), raw, nullptr), GRAPH_LITE_OK);
    }
    graph_lite_filter* raw = nullptr;
    ASSERT_EQ(graph_lite_filter_create(&raw), GRAPH_LITE_OK);
    const std::unique_ptr<graph_lite_filter, decltype(&graph_lite_filter_destroy)> half(
        raw, &graph_lite_filter_destroy);
    ASSERT_EQ(graph_lite_filter_add_edge_tag(half.get(), 1), GRAPH_LITE_OK);
    Ids ids(kNodes);
    Ids labels(kNodes);
    std::vector<float> scores(kNodes);
    uint64_t count = 0;
    graph_lite_status status = GRAPH_LITE_ERR_IO;
    const size_t both = bytes_of([&] {
        status = graph_lite_label_propagation(g.get(), half.get(), 1, ids.data(), labels.data(),
                                              kNodes, &count, nullptr);
    });
    ASSERT_EQ(status, GRAPH_LITE_OK);
    // 4 bytes an admitted edge and direction, and per-node tables.
    EXPECT_LT(both, 4 * kEdges + 200 * kNodes);
    const size_t incoming = bytes_of([&] {
        status = graph_lite_pagerank(g.get(), half.get(), 0.85, 1, 0.0, nullptr, 0, ids.data(),
                                     scores.data(), kNodes, &count);
    });
    ASSERT_EQ(status, GRAPH_LITE_OK);
    EXPECT_LT(incoming, 2 * kEdges + 100 * kNodes);
}

// A filter that admits nothing makes an empty subgraph: OK with count 0, and
// nothing graph-sized built for it — refuse every allocation and it still is.
TEST(GraphLiteAlgoAlloc, EmptySubgraphAnswersWithoutAllocating) {
    const GraphPtr g = edgeless(100000);
    graph_lite_filter* raw = nullptr;
    ASSERT_EQ(graph_lite_filter_create(&raw), GRAPH_LITE_OK);
    const std::unique_ptr<graph_lite_filter, decltype(&graph_lite_filter_destroy)> none(
        raw, &graph_lite_filter_destroy);
    ASSERT_EQ(graph_lite_filter_add_node_tag(none.get(), 999), GRAPH_LITE_OK);
    uint64_t count = 99;
    uint64_t groups = 99;
    graph_lite_status wcc = GRAPH_LITE_ERR_IO;
    graph_lite_status rank = GRAPH_LITE_ERR_IO;
    {
        const AllocProbe::Scope refuse_all(1);
        wcc = graph_lite_wcc(g.get(), none.get(), nullptr, nullptr, 0, &count, &groups);
        rank = graph_lite_pagerank(g.get(), none.get(), 0.85, 5, 0.0, nullptr, 0, nullptr, nullptr,
                                   0, &count);
    }
    EXPECT_EQ(wcc, GRAPH_LITE_OK);
    EXPECT_EQ(rank, GRAPH_LITE_OK);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(groups, 0U);
    const graph_lite_id seed = 1; // live, but not admitted
    EXPECT_EQ(graph_lite_pagerank(g.get(), none.get(), 0.85, 5, 0.0, &seed, 1, nullptr, nullptr, 0,
                                  &count),
              GRAPH_LITE_ERR_NOT_FOUND);
}

// A path query answered by an O(1) dead end allocates nothing — not even its
// filter — so it stays NO_PATH with every allocation refused.
TEST(GraphLiteAlgoAlloc, DeadEndPathNeedsNoAllocation) {
    const GraphPtr g = edgeless(2);
    graph_lite_filter* raw = nullptr;
    ASSERT_EQ(graph_lite_filter_create(&raw), GRAPH_LITE_OK);
    const std::unique_ptr<graph_lite_filter, decltype(&graph_lite_filter_destroy)> two(
        raw, &graph_lite_filter_destroy);
    ASSERT_EQ(graph_lite_filter_add_node_tag(two.get(), 1), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_filter_add_node_tag(two.get(), 2), GRAPH_LITE_OK);
    uint64_t count = 99;
    graph_lite_status filtered = GRAPH_LITE_ERR_IO;
    graph_lite_status legacy = GRAPH_LITE_ERR_IO;
    {
        const AllocProbe::Scope refuse_all(1);
        filtered = graph_lite_shortest_path_filtered(g.get(), 1, 2, GRAPH_LITE_WALK_FORWARD,
                                                     two.get(), nullptr, 0, &count);
        legacy = graph_lite_shortest_path(g.get(), 1, 2, GRAPH_LITE_WALK_FORWARD, 1, 1, 0, 0,
                                          nullptr, 0, &count);
    }
    EXPECT_EQ(filtered, GRAPH_LITE_ERR_NO_PATH);
    EXPECT_EQ(legacy, GRAPH_LITE_ERR_NO_PATH);
}

} // namespace
