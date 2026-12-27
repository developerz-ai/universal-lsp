// Complexity bounds of the store, asserted as counts — probes, records,
// allocated bytes — never as wall time. Each test pins one cost that must not
// scale with the graph: the hash index under chosen keys, the overlay's
// per-node records, live degree, delete-only reclamation, and the working set
// of a walk. Generic node/edge vocabulary only.
// Guard: scripts/lint/graph-lite-vocabulary.ts
#include "graph-lite.h"

#include "alloc_probe.hpp"
#include "coordination.hpp"
#include "model_test_support.h"
#include "store.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace {

using graph_lite::internal::mix64;
using graph_lite::internal::TagTable;
using graph_lite::internal::U64Map;
using graph_lite_test::AllocProbe;

// Inverse of x ^= x >> shift.
uint64_t unshift(uint64_t y, unsigned shift) {
    uint64_t x = y;
    for (unsigned done = shift; done < 64; done += shift)
        x = y ^ (x >> shift);
    return x;
}

// Inverse of an odd multiplier mod 2^64 (Newton: each step doubles the bits).
uint64_t inverse(uint64_t a) {
    uint64_t x = a;
    for (int i = 0; i < 6; ++i)
        x *= 2 - a * x;
    return x;
}

uint64_t unmix64(uint64_t y) {
    y = unshift(y, 31);
    y *= inverse(0x94d049bb133111ebULL);
    y = unshift(y, 27);
    y *= inverse(0xbf58476d1ce4e5b9ULL);
    return unshift(y, 30);
}

// Keys whose first-seed hash has 32 low zero bits: one home bucket at every
// table size up to 2^32. What a crafted file of tags would hold.
std::vector<uint64_t> colliding_keys(size_t count) {
    std::vector<uint64_t> keys;
    for (uint64_t i = 1; i <= count; ++i) {
        const uint64_t key = unmix64(i << 32) ^ U64Map::kFirstSeed;
        EXPECT_EQ(mix64(key ^ U64Map::kFirstSeed) & 0xffffffffULL, 0u);
        keys.push_back(key);
    }
    return keys;
}

// Rebuilds pure growth costs: the first table, then one per doubling.
uint64_t growths(size_t keys) {
    uint64_t count = 1;
    for (size_t capacity = 16; keys * 2 > capacity; capacity *= 2)
        ++count;
    return count;
}

// n keys sharing one bucket: every operation stays within kMaxReach probes and
// the table rebuilds a logarithmic number of times — linear total, where
// unbounded linear probing pays n^2/2.
TEST(StoreBounds, CraftedCollidingKeysStayLinear) {
    constexpr size_t kKeys = 20000;
    const std::vector<uint64_t> keys = colliding_keys(kKeys);
    U64Map map;
    for (size_t i = 0; i < keys.size(); ++i)
        map.insert(keys[i], i);
    EXPECT_LE(map.reach(), U64Map::kMaxReach);
    EXPECT_LE(map.rebuilds(), growths(kKeys) + 2 * U64Map::kSeedsPerSize);
    for (size_t i = 0; i < keys.size(); ++i) {
        const uint64_t* found = map.find(keys[i]);
        ASSERT_NE(found, nullptr);
        EXPECT_EQ(U64Map::value(found), i);
    }
    EXPECT_EQ(map.find(unmix64(uint64_t{kKeys + 1} << 32) ^ U64Map::kFirstSeed), nullptr);

    TagTable tags; // the path a loaded file's tags take
    for (const uint64_t key : keys)
        (void)tags.intern(key);
    EXPECT_EQ(tags.size(), kKeys);
    EXPECT_EQ(tags.find(keys.back()), kKeys - 1);
}

// Ordinary keys never pay for the defence: growth is the only rebuild.
TEST(StoreBounds, SequentialKeysOnlyGrow) {
    constexpr size_t kKeys = 300000;
    U64Map map;
    for (uint64_t key = 0; key < kKeys; ++key)
        map.insert(key, key);
    EXPECT_EQ(map.rebuilds(), growths(kKeys));
    EXPECT_LE(map.reach(), U64Map::kMaxReach);
}

// Erase shifts back instead of leaving tombstones; the map matches a model
// through random churn, collisions included.
TEST(StoreBounds, EraseMatchesModel) {
    std::mt19937_64 rng(7);
    const std::vector<uint64_t> crafted = colliding_keys(200);
    std::map<uint64_t, uint64_t> model;
    U64Map map;
    for (int step = 0; step < 20000; ++step) {
        const uint64_t key = rng() % 2 == 0 ? crafted[rng() % crafted.size()] : rng() % 512;
        const bool present = model.count(key) != 0;
        if (rng() % 3 == 0) {
            EXPECT_EQ(map.erase(key), present);
            model.erase(key);
        } else if (present) {
            map.assign(key, static_cast<uint64_t>(step));
            model[key] = static_cast<uint64_t>(step);
        } else {
            map.insert(key, static_cast<uint64_t>(step));
            model[key] = static_cast<uint64_t>(step);
        }
    }
    EXPECT_EQ(map.size(), model.size());
    for (const auto& [key, value] : model) {
        const uint64_t* found = map.find(key);
        ASSERT_NE(found, nullptr);
        EXPECT_EQ(U64Map::value(found), value);
    }
}

GraphPtr compacted_nodes(size_t count, Ids& nodes) {
    GraphPtr g = make_graph();
    for (size_t i = 0; i < count; ++i)
        nodes.push_back(add_node(g.get()));
    g->compact();
    return g;
}

// One edge into a large compacted graph costs two records, not one per node.
TEST(StoreBounds, OverlayRecordsOnlyForTouchedNodes) {
    Ids nodes;
    GraphPtr g = compacted_nodes(100000, nodes);
    uint64_t before = 0;
    ASSERT_EQ(graph_lite_graph_memory_usage(g.get(), &before), GRAPH_LITE_OK);
    (void)add_edge(g.get(), nodes[10], nodes[20]);
    uint64_t after = 0;
    ASSERT_EQ(graph_lite_graph_memory_usage(g.get(), &after), GRAPH_LITE_OK);
    EXPECT_EQ(g->store.delta().record_count(), 2u);
    EXPECT_FALSE(g->store.delta().dense());
    EXPECT_LT(after - before, 4096u) << "the overlay grew with the node count";
}

// A small batch onto a large compacted graph prepares records for the nodes it
// touches — endpoints of its edges, a removed node and its neighbours — and no
// others, and every degree it adjusts reads back exactly.
TEST(StoreBounds, BatchRecordsOnlyForTouchedNodes) {
    Ids nodes;
    GraphPtr g = compacted_nodes(100000, nodes);
    const graph_lite_id spoke = add_edge(g.get(), nodes[1], nodes[2]);
    g->compact(); // the spoke lands in the base: no record left
    ASSERT_EQ(g->store.delta().record_count(), 0u);

    graph_lite_id first_node = 0;
    graph_lite_id first_edge = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 1, &first_node), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), 2, &first_edge), GRAPH_LITE_OK);
    graph_lite_batch* batch = nullptr;
    ASSERT_EQ(graph_lite_batch_create(&batch), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_node(batch, first_node, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(batch, first_edge, nodes[10], first_node, 0),
              GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(batch, first_edge + 1, first_node, nodes[2], 0),
              GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_remove_node(batch, nodes[1]), GRAPH_LITE_OK); // kills the spoke
    ASSERT_EQ(graph_lite_batch_apply(g.get(), batch, nullptr), GRAPH_LITE_OK);
    graph_lite_batch_destroy(batch);

    // nodes[1], nodes[2], nodes[10] and the fresh node: four records.
    EXPECT_EQ(g->store.delta().record_count(), 4u);
    EXPECT_FALSE(g->store.delta().dense());
    EXPECT_EQ(graph_lite_edge_info(g.get(), spoke, nullptr, nullptr, nullptr),
              GRAPH_LITE_ERR_NOT_FOUND);
    uint64_t degree = 9;
    ASSERT_EQ(graph_lite_node_in_degree(g.get(), nodes[2], &degree), GRAPH_LITE_OK);
    EXPECT_EQ(degree, 1u); // the spoke died, the fresh edge arrived
    ASSERT_EQ(graph_lite_node_out_degree(g.get(), first_node, &degree), GRAPH_LITE_OK);
    EXPECT_EQ(degree, 1u);
    ASSERT_EQ(graph_lite_node_out_degree(g.get(), nodes[10], &degree), GRAPH_LITE_OK);
    EXPECT_EQ(degree, 1u);
}

// Removing an edge of a big compacted hub leaves every other node's degree a
// slice length: no record, nothing to scan. The hub's own degree is its slice
// length plus one adjustment.
TEST(StoreBounds, LiveDegreeIsSliceLengthPlusRecord) {
    GraphPtr g = make_graph();
    const graph_lite_id hub = add_node(g.get());
    const graph_lite_id a = add_node(g.get());
    const graph_lite_id b = add_node(g.get());
    for (int i = 0; i < 1000; ++i) // records stay sparse: few nodes touched
        (void)add_node(g.get());
    Ids spokes;
    for (int i = 0; i < 5000; ++i)
        spokes.push_back(add_edge(g.get(), hub, i % 2 == 0 ? a : b));
    const graph_lite_id unrelated = add_edge(g.get(), a, b);
    g->compact();
    const auto& store = g->store;
    const uint32_t dense_hub = store.node_dense(hub);

    ASSERT_EQ(graph_lite_remove_edge(g.get(), unrelated), GRAPH_LITE_OK);
    EXPECT_EQ(store.delta().lists(dense_hub), nullptr) << "the hub was never touched";
    uint64_t degree = 0;
    ASSERT_EQ(graph_lite_node_out_degree(g.get(), hub, &degree), GRAPH_LITE_OK);
    EXPECT_EQ(degree, 5000u);

    for (size_t i = 0; i < 100; ++i)
        ASSERT_EQ(graph_lite_remove_edge(g.get(), spokes[i]), GRAPH_LITE_OK);
    ASSERT_NE(store.delta().lists(dense_hub), nullptr);
    EXPECT_EQ(store.degree<true>(dense_hub), 4900u);
    ASSERT_EQ(graph_lite_node_out_degree(g.get(), hub, &degree), GRAPH_LITE_OK);
    EXPECT_EQ(degree, 4900u);
    ASSERT_EQ(graph_lite_node_in_degree(g.get(), a, &degree), GRAPH_LITE_OK);
    EXPECT_EQ(degree, 2450u); // even spokes 100.. remain, the unrelated edge is gone
}

// Every parallel edge between two nodes removed: both endpoints read as having
// no edges, and a walk from either visits nothing past itself.
TEST(StoreBounds, FullyDeadListIsSkipped) {
    GraphPtr g = make_graph();
    const graph_lite_id a = add_node(g.get());
    const graph_lite_id b = add_node(g.get());
    Ids parallel;
    for (int i = 0; i < 3000; ++i)
        parallel.push_back(add_edge(g.get(), a, b));
    g->compact();
    for (const graph_lite_id e : parallel)
        ASSERT_EQ(graph_lite_remove_edge(g.get(), e), GRAPH_LITE_OK);
    const uint32_t dense_a = g->store.node_dense(a);
    EXPECT_EQ(g->store.degree<true>(dense_a), 0u);
    uint64_t visits = 0;
    g->store.for_each_adjacent<true>(dense_a, [&visits](uint32_t, uint32_t) noexcept { ++visits; });
    EXPECT_EQ(visits, 0u);
}

// Removals alone compact: once the tombstones reach the base's size, the next
// removal folds them away. No add is needed to reclaim a deleted base.
TEST(StoreBounds, DeleteOnlyWorkloadCompacts) {
    Ids nodes;
    GraphPtr g = compacted_nodes(8192, nodes);
    for (size_t i = 0; i < 6000; ++i)
        ASSERT_EQ(graph_lite_remove_node(g.get(), nodes[i]), GRAPH_LITE_OK);
    EXPECT_LT(g->store.base().node_count(), 8192u) << "no removal ran the compaction trigger";
    EXPECT_EQ(graph_lite_node_count(g.get()), 2192u);
    for (size_t i = 6000; i < nodes.size(); ++i) {
        uint64_t degree = 1;
        ASSERT_EQ(graph_lite_node_out_degree(g.get(), nodes[i], &degree), GRAPH_LITE_OK);
    }
}

size_t bytes_of(const std::function<void()>& fn) {
    AllocProbe::Tally tally;
    fn();
    return tally.total();
}

// Walk and path answers that need no search allocate nothing graph-sized; a
// walk that reaches a few nodes allocates a few pages.
TEST(StoreBounds, WalkWorkingSetFollowsTheWalk) {
    Ids nodes;
    GraphPtr g = compacted_nodes(200000, nodes); // graph-sized bitmap: 25 KB
    (void)add_edge(g.get(), nodes[5], nodes[150000]);
    (void)add_edge(g.get(), nodes[150000], nodes[7]);
    const graph_lite_graph* graph = g.get();

    graph_lite_traversal* walk = nullptr;
    EXPECT_LT(bytes_of([&] {
                  EXPECT_EQ(
                      graph_lite_traversal_open(graph, nodes[5], GRAPH_LITE_WALK_BREADTH_FIRST,
                                                GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, 10, 0, &walk),
                      GRAPH_LITE_OK);
              }),
              1024u)
        << "zero-result walk";
    graph_lite_traversal_destroy(walk);

    uint64_t count = 0;
    graph_lite_id path[4] = {};
    EXPECT_LT(bytes_of([&] {
                  EXPECT_EQ(graph_lite_shortest_path(graph, nodes[1], nodes[2],
                                                     GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, path, 4,
                                                     &count),
                            GRAPH_LITE_ERR_NO_PATH);
              }),
              1024u)
        << "path between isolated nodes";

    EXPECT_LT(bytes_of([&] {
                  EXPECT_EQ(
                      graph_lite_traversal_open(graph, nodes[5], GRAPH_LITE_WALK_BREADTH_FIRST,
                                                GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, 10, 10, &walk),
                      GRAPH_LITE_OK);
              }),
              8192u)
        << "three-node walk";
    graph_lite_id id = 0;
    Ids seen;
    while (graph_lite_traversal_next(walk, &id) == GRAPH_LITE_OK)
        seen.push_back(id);
    EXPECT_EQ(seen, (Ids{nodes[5], nodes[150000], nodes[7]}));
    graph_lite_traversal_destroy(walk);

    EXPECT_LT(bytes_of([&] {
                  EXPECT_EQ(graph_lite_shortest_path(graph, nodes[5], nodes[7],
                                                     GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, path, 4,
                                                     &count),
                            GRAPH_LITE_OK);
              }),
              8192u)
        << "two-hop path";
    EXPECT_EQ(count, 3u);
}

// A walk's queue grows for nodes it keeps, never for an edge back to a node
// already met. Here the queue is exactly full when the first such edge is
// read: 8192 nodes, all met from the first, each with one edge back to it.
// Growing for that edge would double the queue, 64 KiB more than the walk
// below may ask for in all.
TEST(StoreBounds, WalkQueueDoesNotGrowForAnEdgeItRefuses) {
    constexpr size_t kNodes = 8192;
    GraphPtr g = make_graph();
    Ids nodes;
    for (size_t i = 0; i < kNodes; ++i)
        nodes.push_back(add_node(g.get()));
    for (size_t i = 1; i < kNodes; ++i)
        (void)add_edge(g.get(), nodes[0], nodes[i]);
    for (size_t i = 1; i < kNodes; ++i)
        (void)add_edge(g.get(), nodes[i], nodes[0]);
    g->compact();

    graph_lite_traversal* walk = nullptr;
    const size_t bytes = bytes_of([&] {
        EXPECT_EQ(graph_lite_traversal_open(g.get(), nodes[0], GRAPH_LITE_WALK_BREADTH_FIRST,
                                            GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, UINT64_MAX,
                                            UINT64_MAX, &walk),
                  GRAPH_LITE_OK);
    });
    Ids seen;
    for (graph_lite_id id = 0; graph_lite_traversal_next(walk, &id) == GRAPH_LITE_OK;)
        seen.push_back(id);
    graph_lite_traversal_destroy(walk);
    EXPECT_EQ(seen, nodes);
    // The queue's doublings up to 8192 entries (64 KiB in all), the 8-byte ids
    // of the answer (64 KiB), the visited set (a table, then 1 KiB of bits).
    EXPECT_LT(bytes, size_t{160} * 1024) << "the queue grew past the nodes it holds";
}

// The search for a path ends at the first node both of its sides have seen. The
// rest of that level is not read: here one neighbour of the start is on the
// path and a hundred thousand after it are not.
TEST(StoreBounds, APathSearchEndsWhereItsSidesMeet) {
    constexpr size_t kLeaves = 100000;
    GraphPtr g = make_graph();
    const graph_lite_id start = add_node(g.get());
    const graph_lite_id middle = add_node(g.get());
    const graph_lite_id target = add_node(g.get());
    (void)add_edge(g.get(), start, middle);
    (void)add_edge(g.get(), middle, target);
    for (size_t i = 0; i < kLeaves; ++i)
        (void)add_edge(g.get(), middle, add_node(g.get()));
    g->compact();
    uint64_t count = 0;
    graph_lite_id path[3] = {};
    EXPECT_LT(bytes_of([&] {
                  EXPECT_EQ(graph_lite_shortest_path(g.get(), start, target,
                                                     GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, path, 3,
                                                     &count),
                            GRAPH_LITE_OK);
              }),
              8192u);
    EXPECT_EQ(Ids(path, path + 3), (Ids{start, middle, target}));
}

// Ids applied in the order they were reserved are never late, and the room a
// batch keeps for late ones is none: it would stay until the next compaction
// and be copied into every snapshot until then.
TEST(StoreBounds, ABatchKeepsRoomForLateIdsOnly) {
    constexpr uint64_t kEdges = 8192;
    const auto grown_by = [](bool late) {
        Ids nodes;
        GraphPtr g = compacted_nodes(20000, nodes);
        graph_lite_id first = 0;
        EXPECT_EQ(graph_lite_reserve_edge_ids(g.get(), kEdges + 1, &first), GRAPH_LITE_OK);
        graph_lite_batch* batch = nullptr;
        EXPECT_EQ(graph_lite_batch_create(&batch), GRAPH_LITE_OK);
        if (late) { // the last id first: every other one then lands below it
            EXPECT_EQ(graph_lite_batch_add_edge(batch, first + kEdges, nodes[0], nodes[1], 1),
                      GRAPH_LITE_OK);
        }
        for (uint64_t i = 0; i < kEdges; ++i)
            EXPECT_EQ(graph_lite_batch_add_edge(batch, first + i, nodes[0], nodes[1], 1),
                      GRAPH_LITE_OK);
        uint64_t before = 0;
        uint64_t after = 0;
        EXPECT_EQ(graph_lite_graph_memory_usage(g.get(), &before), GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_batch_apply(g.get(), batch, nullptr), GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_graph_memory_usage(g.get(), &after), GRAPH_LITE_OK);
        EXPECT_EQ(g->store.edges_in_id_order(), !late);
        graph_lite_batch_destroy(batch);
        return after - before;
    };
    // A row is 32 bytes; ranks and tombstone bits are a few bits an edge.
    EXPECT_LT(grown_by(false), kEdges * 34);
    EXPECT_GT(grown_by(true), kEdges * (32 + 32)); // the map, at a load of one half
}

// A snapshot names the string values of the graph it was taken from; it copies
// none of them. Whichever of the two lets go of a value last frees it.
TEST(StoreBounds, ASnapshotCopiesNoStringValue) {
    constexpr size_t kLength = size_t{1} << 20;
    constexpr int kNodes = 16;
    GraphPtr g = make_graph();
    for (int i = 0; i < kNodes; ++i) {
        const std::string value = std::to_string(i) + std::string(kLength, 'v');
        ASSERT_EQ(
            graph_lite_set_string(g.get(), GRAPH_LITE_NODE, add_node(g.get()), "s", value.c_str()),
            GRAPH_LITE_OK);
    }
    graph_lite_graph* raw = nullptr;
    EXPECT_LT(bytes_of([&] { EXPECT_EQ(graph_lite_snapshot(g.get(), &raw), GRAPH_LITE_OK); }),
              kLength);
    const GraphPtr snapshot(raw);
    for (graph_lite_id id = 1; id <= kNodes; ++id)
        ASSERT_EQ(graph_lite_remove_node(g.get(), id), GRAPH_LITE_OK);
    g.reset();
    std::string read(kLength + 3, '\0');
    size_t length = 0;
    for (graph_lite_id id = 1; id <= kNodes; ++id) {
        ASSERT_EQ(graph_lite_get_string(snapshot.get(), GRAPH_LITE_NODE, id, "s", read.data(),
                                        read.size(), &length),
                  GRAPH_LITE_OK);
        EXPECT_EQ(read.substr(0, length), std::to_string(id - 1) + std::string(kLength, 'v'));
    }
}

// The room ids will take in the rank bitmap is a matter of the blocks they fall
// in, a thousand ids to a block: finding it holds no list of the ids.
TEST(StoreBounds, ARunOfIdsIsReservedByItsBlocks) {
    std::vector<uint64_t> ids(uint64_t{1} << 20);
    for (size_t i = 0; i < ids.size(); ++i)
        ids[i] = i + 1;
    graph_lite::internal::IdRank rank;
    const size_t reserving = bytes_of([&] { rank.reserve_appends(ids); });
    // 172 bytes a block kept, and the block numbers sorted aside.
    EXPECT_LT(reserving, (ids.size() / 1024 + 1) * 256);
}

// What is left of a reservation after a batch consumed ids from it costs its
// ranges, never the size of the batch: a bulk build that consumed every
// reserved id (a warm start rebuilding millions of edges) kept a buffer of
// one range per consumed id for the graph's life.
TEST(StoreBounds, ARemainingReservationHoldsOnlyItsRanges) {
    graph_lite::internal::IdRanges reserved;
    reserved.add(1, 100000);
    std::vector<uint64_t> all(100000);
    std::vector<uint64_t> odd;
    for (uint64_t id = 1; id <= all.size(); ++id) {
        all[id - 1] = id;
        if (id % 2 == 1)
            odd.push_back(id);
    }
    EXPECT_EQ(bytes_of([&] { (void)reserved.without(all); }), 0u);
    // Match one exact-size range buffer, including the STL allocator's
    // alignment padding for a vector of this size.
    std::vector<std::pair<uint64_t, uint64_t>> ranges;
    const auto one_buffer = bytes_of([&] { ranges.reserve(odd.size()); });
    ASSERT_GE(one_buffer, odd.size() * sizeof(ranges.front()));
    EXPECT_EQ(bytes_of([&] { (void)reserved.without(odd); }), one_buffer);
}

} // namespace
