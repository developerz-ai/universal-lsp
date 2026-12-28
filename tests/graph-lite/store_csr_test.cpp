// The CSR base + overlay store against a naive model. Linked against a static
// build of graph-lite's sources (tests/graph-lite/CMakeLists.txt), so it can
// force compaction at any point and read the segment it produced. Generic
// node/edge vocabulary only. Guard: scripts/lint/graph-lite-vocabulary.ts
#include "graph-lite.h"

#include "model_test_support.h"
#include "persistence_temp_file.h"
#include "store.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using graph_lite::internal::kSegmentEdgeBytes;
using graph_lite::internal::kSegmentNodeBytes;

struct ModelEdge {
    graph_lite_id from;
    graph_lite_id to;
    graph_lite_tag tag;
};

// What a naive correct store holds: ordered containers, so every listing the
// store promises ascending is the container's own order.
struct Model {
    std::map<graph_lite_id, graph_lite_tag> nodes;
    std::map<graph_lite_id, ModelEdge> edges;
    std::map<graph_lite_id, std::set<graph_lite_id>> out; // node -> edge ids
    std::map<graph_lite_id, std::set<graph_lite_id>> in;
    std::map<graph_lite_id, int64_t> node_values;    // property "v" on nodes
    std::map<graph_lite_id, std::string> edge_texts; // property "s" on edges

    void add_node(graph_lite_id id, graph_lite_tag tag) {
        nodes[id] = tag;
        out[id];
        in[id];
    }

    void add_edge(graph_lite_id id, const ModelEdge& e) {
        edges[id] = e;
        out[e.from].insert(id);
        in[e.to].insert(id);
    }

    void drop_edge(graph_lite_id id) {
        const ModelEdge e = edges.at(id);
        out[e.from].erase(id);
        in[e.to].erase(id);
        edges.erase(id);
        edge_texts.erase(id);
    }

    void drop_node(graph_lite_id node) {
        std::set<graph_lite_id> incident = out[node];
        incident.insert(in[node].begin(), in[node].end());
        for (const graph_lite_id e : incident)
            drop_edge(e);
        nodes.erase(node);
        out.erase(node);
        in.erase(node);
        node_values.erase(node);
    }

    Ids out_edges(graph_lite_id node) const {
        return Ids(out.at(node).begin(), out.at(node).end());
    }

    Ids in_edges(graph_lite_id node) const { return Ids(in.at(node).begin(), in.at(node).end()); }

    // Breadth-first over ascending edge ids, the walk contract.
    Ids bfs(graph_lite_id start) const {
        Ids order{start};
        std::set<graph_lite_id> seen{start};
        for (size_t next = 0; next < order.size(); ++next)
            for (const graph_lite_id e : out.at(order[next]))
                if (seen.insert(edges.at(e).to).second)
                    order.push_back(edges.at(e).to);
        return order;
    }
};

Ids list(const graph_lite_graph* g, graph_lite_id node, bool out) {
    size_t count = 0;
    const auto call = out ? graph_lite_out_edges : graph_lite_in_edges;
    const graph_lite_status probe = call(g, node, nullptr, 0, &count);
    EXPECT_TRUE(probe == GRAPH_LITE_OK || probe == GRAPH_LITE_ERR_BUFFER_TOO_SMALL);
    Ids ids(count);
    if (count > 0) {
        EXPECT_EQ(call(g, node, ids.data(), ids.size(), &count), GRAPH_LITE_OK);
    }
    return ids;
}

Ids neighbors(const graph_lite_graph* g, graph_lite_id node, bool out) {
    uint64_t degree = 0;
    EXPECT_EQ(out ? graph_lite_node_out_degree(g, node, &degree)
                  : graph_lite_node_in_degree(g, node, &degree),
              GRAPH_LITE_OK);
    Ids ids(static_cast<size_t>(degree));
    uint64_t count = 0;
    EXPECT_EQ(out ? graph_lite_node_out_neighbors(g, node, ids.data(), degree, &count)
                  : graph_lite_node_in_neighbors(g, node, ids.data(), degree, &count),
              GRAPH_LITE_OK);
    EXPECT_EQ(count, degree);
    return ids;
}

Ids drain(const graph_lite_graph* g, graph_lite_cursor_kind kind) {
    graph_lite_cursor* cursor = nullptr;
    EXPECT_EQ(graph_lite_cursor_open(g, kind, 0, &cursor), GRAPH_LITE_OK);
    Ids ids;
    graph_lite_id id = 0;
    while (graph_lite_cursor_next(cursor, &id) == GRAPH_LITE_OK)
        ids.push_back(id);
    graph_lite_cursor_destroy(cursor);
    return ids;
}

Ids walk(const graph_lite_graph* g, graph_lite_id start) {
    graph_lite_traversal* t = nullptr;
    EXPECT_EQ(graph_lite_traversal_open(g, start, GRAPH_LITE_WALK_BREADTH_FIRST,
                                        GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, UINT64_MAX, UINT64_MAX,
                                        &t),
              GRAPH_LITE_OK);
    Ids ids;
    graph_lite_id id = 0;
    while (graph_lite_traversal_next(t, &id) == GRAPH_LITE_OK)
        ids.push_back(id);
    graph_lite_traversal_destroy(t);
    return ids;
}

// Everything the C ABI can say about the graph, against the model.
::testing::AssertionResult matches(const graph_lite_graph* g, const Model& m,
                                   const std::vector<graph_lite_id>& dead_nodes) {
    if (graph_lite_node_count(g) != m.nodes.size() || graph_lite_edge_count(g) != m.edges.size())
        return ::testing::AssertionFailure() << "counts differ";
    Ids want_nodes;
    for (const auto& [id, tag] : m.nodes)
        want_nodes.push_back(id);
    if (drain(g, GRAPH_LITE_CURSOR_NODES) != want_nodes)
        return ::testing::AssertionFailure() << "node cursor differs";
    Ids want_edges;
    for (const auto& [id, e] : m.edges)
        want_edges.push_back(id);
    if (drain(g, GRAPH_LITE_CURSOR_EDGES) != want_edges)
        return ::testing::AssertionFailure() << "edge cursor differs";
    for (const auto& [id, tag] : m.nodes) {
        graph_lite_tag got = 0;
        if (graph_lite_node_tag(g, id, &got) != GRAPH_LITE_OK || got != tag)
            return ::testing::AssertionFailure() << "tag of node " << id;
        const Ids out = m.out_edges(id);
        const Ids in = m.in_edges(id);
        if (list(g, id, true) != out || list(g, id, false) != in)
            return ::testing::AssertionFailure() << "edge lists of node " << id;
        Ids out_nbrs;
        for (const graph_lite_id e : out)
            out_nbrs.push_back(m.edges.at(e).to);
        Ids in_nbrs;
        for (const graph_lite_id e : in)
            in_nbrs.push_back(m.edges.at(e).from);
        if (neighbors(g, id, true) != out_nbrs || neighbors(g, id, false) != in_nbrs)
            return ::testing::AssertionFailure() << "neighbors of node " << id;
        int64_t value = 0;
        const auto v = m.node_values.find(id);
        const graph_lite_status st = graph_lite_get_int(g, GRAPH_LITE_NODE, id, "v", &value);
        if (v == m.node_values.end() ? st != GRAPH_LITE_ERR_NOT_FOUND
                                     : st != GRAPH_LITE_OK || value != v->second)
            return ::testing::AssertionFailure() << "property of node " << id;
    }
    for (const auto& [id, e] : m.edges) {
        graph_lite_id from = 0;
        graph_lite_id to = 0;
        graph_lite_tag tag = 0;
        if (graph_lite_edge_info(g, id, &from, &to, &tag) != GRAPH_LITE_OK || from != e.from ||
            to != e.to || tag != e.tag)
            return ::testing::AssertionFailure() << "edge " << id;
        char text[32];
        size_t len = 0;
        const auto s = m.edge_texts.find(id);
        const graph_lite_status st =
            graph_lite_get_string(g, GRAPH_LITE_EDGE, id, "s", text, sizeof text, &len);
        if (s == m.edge_texts.end() ? st != GRAPH_LITE_ERR_NOT_FOUND
                                    : st != GRAPH_LITE_OK || s->second != text)
            return ::testing::AssertionFailure() << "property of edge " << id;
    }
    for (const graph_lite_id id : dead_nodes) {
        graph_lite_tag tag = 0;
        if (graph_lite_node_tag(g, id, &tag) != GRAPH_LITE_ERR_NOT_FOUND)
            return ::testing::AssertionFailure() << "dead node " << id << " answers";
    }
    if (!m.nodes.empty() && walk(g, m.nodes.begin()->first) != m.bfs(m.nodes.begin()->first))
        return ::testing::AssertionFailure() << "walk differs";
    return ::testing::AssertionSuccess();
}

// Random add/remove/property/compact sequences, compared after every op. Three
// fixed seeds, one test each so ctest runs them side by side; compaction fires
// both on demand and by the store's own trigger.
class StoreCsrChurn : public ::testing::TestWithParam<uint64_t> {};

TEST_P(StoreCsrChurn, ShadowModelMatchesAfterEveryOperation) {
    const uint64_t seed = GetParam();
    GraphPtr g = make_graph();
    Model m;
    std::vector<graph_lite_id> dead;
    std::mt19937_64 rng(seed);
    const auto pick = [&](const auto& map) {
        auto it = map.begin();
        std::advance(it, static_cast<long>(rng() % map.size()));
        return it->first;
    };
    for (int op = 0; op < 1500; ++op) {
        const uint64_t roll = rng() % 100;
        if (roll < 20 || m.nodes.size() < 2) {
            const graph_lite_tag tag = rng() % 5;
            m.add_node(add_node(g.get(), tag), tag);
        } else if (roll < 60) {
            const graph_lite_id from = pick(m.nodes);
            const graph_lite_id to = pick(m.nodes);
            const graph_lite_tag tag = rng() % 3;
            m.add_edge(add_edge(g.get(), from, to, tag), {from, to, tag});
        } else if (roll < 68) {
            const graph_lite_id id = pick(m.nodes);
            ASSERT_EQ(graph_lite_remove_node(g.get(), id), GRAPH_LITE_OK);
            m.drop_node(id);
            dead.push_back(id);
        } else if (roll < 80 && !m.edges.empty()) {
            const graph_lite_id id = pick(m.edges);
            ASSERT_EQ(graph_lite_remove_edge(g.get(), id), GRAPH_LITE_OK);
            m.drop_edge(id);
        } else if (roll < 88) {
            const graph_lite_id id = pick(m.nodes);
            const auto value = static_cast<int64_t>(rng() % 1000);
            ASSERT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, id, "v", value), GRAPH_LITE_OK);
            m.node_values[id] = value;
        } else if (roll < 96 && !m.edges.empty()) {
            const graph_lite_id id = pick(m.edges);
            const std::string text = "t" + std::to_string(rng() % 50);
            ASSERT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_EDGE, id, "s", text.c_str()),
                      GRAPH_LITE_OK);
            m.edge_texts[id] = text;
        } else {
            g->compact();
            ASSERT_EQ(g->store.delta().edge_count(), 0u);
        }
        ASSERT_TRUE(matches(g.get(), m, dead)) << "seed " << seed << " op " << op;
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, StoreCsrChurn,
                         ::testing::Values(uint64_t{1}, uint64_t{7}, uint64_t{1234}));

// Edge ids ascend in every list, across a base slice with tombstones and the
// overlay list after it.
TEST(StoreCsr, ListsAscendAcrossBaseTombstonesAndOverlay) {
    GraphPtr g = make_graph();
    const graph_lite_id a = add_node(g.get());
    const graph_lite_id b = add_node(g.get());
    Ids out;
    for (int i = 0; i < 6; ++i)
        out.push_back(add_edge(g.get(), i % 2 == 0 ? a : b, a));
    g->compact();
    ASSERT_EQ(g->store.base().edge_count(), 6u);
    ASSERT_EQ(graph_lite_remove_edge(g.get(), out[2]), GRAPH_LITE_OK);
    const graph_lite_id late1 = add_edge(g.get(), a, a);
    const graph_lite_id late2 = add_edge(g.get(), b, a);
    ASSERT_EQ(g->store.delta().edge_count(), 2u);
    EXPECT_EQ(list(g.get(), a, true), (Ids{out[0], out[4], late1}));
    EXPECT_EQ(list(g.get(), a, false), (Ids{out[0], out[1], out[3], out[4], out[5], late1, late2}));
    EXPECT_EQ(neighbors(g.get(), b, true), (Ids{a, a, a, a})); // three base, one overlay
}

// Per-tag posting lists: base members then overlay members, tombstones
// filtered, ascending throughout; a tag nobody carries yields nothing.
TEST(StoreCsr, TagPostingsMergeBaseAndOverlay) {
    GraphPtr g = make_graph();
    Ids seven;
    for (int i = 0; i < 10; ++i) {
        const graph_lite_id id = add_node(g.get(), i % 3 == 0 ? 7 : 8);
        if (i % 3 == 0)
            seven.push_back(id);
    }
    const graph_lite_id e1 = add_edge(g.get(), seven[0], seven[1], 5);
    (void)add_edge(g.get(), seven[1], seven[2], 6);
    g->compact();
    ASSERT_EQ(graph_lite_remove_node(g.get(), seven[1]), GRAPH_LITE_OK); // kills both edges
    const graph_lite_id fresh = add_node(g.get(), 7);
    const graph_lite_id e3 = add_edge(g.get(), fresh, seven[0], 5);

    Ids got;
    g->store.nodes_with_tag(7, got);
    EXPECT_EQ(got, (Ids{seven[0], seven[2], seven[3], fresh}));
    got.clear();
    g->store.edges_with_tag(5, got);
    EXPECT_EQ(got, Ids{e3});
    EXPECT_NE(e1, e3);
    got.clear();
    g->store.nodes_with_tag(99, got);
    EXPECT_TRUE(got.empty());
}

// Bulk adds compact on their own and leave a bounded overlay behind.
TEST(StoreCsr, AddsTriggerCompactionAndBoundTheOverlay) {
    GraphPtr g = make_graph();
    Ids nodes;
    for (int i = 0; i < 5000; ++i)
        nodes.push_back(add_node(g.get()));
    for (int i = 0; i < 20000; ++i)
        (void)add_edge(g.get(), nodes[static_cast<size_t>(i * 7) % nodes.size()],
                       nodes[static_cast<size_t>(i * 13) % nodes.size()]);
    const auto& store = g->store;
    EXPECT_GT(store.base().edge_count(), 0u);
    EXPECT_LE(uint64_t{store.delta().node_count()} + store.delta().edge_count(),
              uint64_t{store.base().node_count()} + store.base().edge_count());
}

// Tombstones count toward the trigger: a compacted base whose every node was
// removed is folded away by the next add, which then sits alone in the overlay.
TEST(StoreCsr, TombstonesTriggerCompaction) {
    GraphPtr g = make_graph();
    Ids nodes;
    for (int i = 0; i < 1024; ++i)
        nodes.push_back(add_node(g.get()));
    g->compact();
    ASSERT_EQ(g->store.base().node_count(), 1024u);
    for (const graph_lite_id id : nodes)
        ASSERT_EQ(graph_lite_remove_node(g.get(), id), GRAPH_LITE_OK);
    ASSERT_TRUE(g->store.wants_compaction());
    const graph_lite_id fresh = add_node(g.get());
    EXPECT_EQ(g->store.base().node_count(), 0u) << "the dead base survived the add";
    EXPECT_EQ(g->store.delta().node_count(), 1u);
    EXPECT_EQ(g->store.node_slots(), 1u);
    EXPECT_EQ(graph_lite_node_count(g.get()), 1u);
    graph_lite_tag tag = 0;
    EXPECT_EQ(graph_lite_node_tag(g.get(), fresh, &tag), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_node_tag(g.get(), nodes.front(), &tag), GRAPH_LITE_ERR_NOT_FOUND);
}

// The footprint budget: at most 32 bytes per node and 48 per edge, both
// directions materialized, no properties, under a fixed seed — in the compacted
// state and with an overlay pending.
TEST(StoreCsr, FootprintStaysWithinBudget) {
    constexpr uint64_t kNodes = 20000;
    constexpr uint64_t kEdges = 100000;
    GraphPtr g = make_graph();
    std::mt19937_64 rng(12345);
    Ids nodes;
    for (uint64_t i = 0; i < kNodes; ++i)
        nodes.push_back(add_node(g.get(), rng() % 16));
    for (uint64_t i = 0; i < kEdges; ++i)
        (void)add_edge(g.get(), nodes[rng() % kNodes], nodes[rng() % kNodes], rng() % 16);
    const uint64_t budget = 32 * kNodes + 48 * kEdges;
    uint64_t bytes = 0;
    ASSERT_EQ(graph_lite_graph_memory_usage(g.get(), &bytes), GRAPH_LITE_OK);
    EXPECT_LE(bytes, budget) << "with overlay: " << bytes << " bytes";
    g->compact();
    ASSERT_EQ(graph_lite_graph_memory_usage(g.get(), &bytes), GRAPH_LITE_OK);
    EXPECT_LE(bytes, budget) << "compacted: " << bytes << " bytes";
    EXPECT_LE(bytes, kSegmentNodeBytes * kNodes + kSegmentEdgeBytes * kEdges + 64 * 1024)
        << "a compacted store is its segment plus bitmaps";
}

// Ids that follow each other, as those of a graph nothing was removed from do,
// are known from the first of them: they cost nothing until a gap comes.
TEST(StoreCsr, IdsThatFollowEachOtherAreNotStored) {
    constexpr uint64_t kNodes = 20000;
    constexpr uint64_t kEdges = 100000;
    constexpr uint64_t kSlack = 64 * 1024; // the bitmaps and tag tables
    constexpr uint64_t kListed = kSegmentNodeBytes * kNodes + kSegmentEdgeBytes * kEdges;
    GraphPtr g = make_graph();
    Ids nodes;
    for (uint64_t i = 0; i < kNodes; ++i)
        nodes.push_back(add_node(g.get(), i % 16));
    const auto ends = [&nodes](uint64_t i) {
        return std::pair{nodes[i * 7 % kNodes], nodes[i * 13 % kNodes]};
    };
    Ids edges;
    for (uint64_t i = 0; i < kEdges; ++i)
        edges.push_back(add_edge(g.get(), ends(i).first, ends(i).second, i % 16));
    const auto compacted = [&g] {
        g->compact();
        uint64_t bytes = 0;
        EXPECT_EQ(graph_lite_graph_memory_usage(g.get(), &bytes), GRAPH_LITE_OK);
        return bytes;
    };
    const auto expect_edge = [&](uint64_t i) {
        graph_lite_id from = 0;
        graph_lite_id to = 0;
        graph_lite_tag tag = 0;
        EXPECT_EQ(graph_lite_edge_info(g.get(), edges[i], &from, &to, &tag), GRAPH_LITE_OK);
        EXPECT_EQ((std::pair{from, to}), ends(i)) << "edge " << i;
        EXPECT_EQ(tag, i % 16) << "edge " << i;
    };

    EXPECT_LE(compacted(), kListed - 8 * (kNodes + kEdges) + kSlack);
    for (const uint64_t i : {uint64_t{0}, uint64_t{1}, kEdges / 2, kEdges - 1})
        expect_edge(i);

    ASSERT_EQ(graph_lite_remove_edge(g.get(), edges[kEdges / 2]), GRAPH_LITE_OK);
    const uint64_t with_gap = compacted();
    EXPECT_GE(with_gap, kListed - 8 * kNodes - kSegmentEdgeBytes) << "edge ids are listed now";
    EXPECT_LE(with_gap, kListed - 8 * kNodes + kSlack) << "node ids still follow each other";
    for (const uint64_t i : {uint64_t{0}, kEdges / 2 - 1, kEdges / 2 + 1, kEdges - 1})
        expect_edge(i);
}

// A counter one short of UINT64_MAX — legal in a loaded file — issues that last
// id once; every add after it is refused with OUT_OF_MEMORY (the space is
// spent, like a full slot space) before anything is reserved. Never a wrap,
// never id 0, never a half-added entity; and the spent graph saves to a file
// that loads back and refuses the same way.
TEST(StoreCsr, ExhaustedIdCountersRefuseCleanly) {
    constexpr graph_lite_id kLast = UINT64_MAX - 1;
    GraphPtr g = make_graph();
    const graph_lite_id seed = add_node(g.get());
    g->store.reserve_ids(kLast, kLast);
    const graph_lite_id last_node = add_node(g.get(), 5);
    ASSERT_EQ(last_node, kLast);
    const graph_lite_id last_edge = add_edge(g.get(), seed, last_node, 6);
    ASSERT_EQ(last_edge, kLast);

    const auto expect_spent = [](graph_lite_graph* graph, graph_lite_id a, graph_lite_id b) {
        graph_lite_id id = kInvalidId;
        EXPECT_EQ(graph_lite_add_node(graph, 1, &id), GRAPH_LITE_ERR_OUT_OF_MEMORY);
        EXPECT_EQ(graph_lite_add_node(graph, 1, &id), GRAPH_LITE_ERR_OUT_OF_MEMORY);
        EXPECT_EQ(graph_lite_add_edge(graph, a, b, 1, &id), GRAPH_LITE_ERR_OUT_OF_MEMORY);
        EXPECT_EQ(graph_lite_add_edge(graph, a, b, 1, &id), GRAPH_LITE_ERR_OUT_OF_MEMORY);
        EXPECT_EQ(id, kInvalidId);
        EXPECT_EQ(graph->store.next_node_id(), UINT64_MAX);
        EXPECT_EQ(graph->store.next_edge_id(), UINT64_MAX);
        EXPECT_EQ(graph_lite_node_count(graph), 2u);
        EXPECT_EQ(graph_lite_edge_count(graph), 1u);
        graph_lite_tag tag = 0;
        EXPECT_EQ(graph_lite_node_tag(graph, 0, &tag), GRAPH_LITE_ERR_NOT_FOUND);
        EXPECT_EQ(graph_lite_node_tag(graph, UINT64_MAX, &tag), GRAPH_LITE_ERR_NOT_FOUND);
        EXPECT_EQ(graph_lite_edge_info(graph, 0, nullptr, nullptr, nullptr),
                  GRAPH_LITE_ERR_NOT_FOUND);
        EXPECT_EQ(graph_lite_node_tag(graph, b, &tag), GRAPH_LITE_OK);
        EXPECT_EQ(tag, 5u);
        EXPECT_EQ(out_of(graph, a), Ids{kLast});
    };
    expect_spent(g.get(), seed, last_node);

    TempFile file("spent.glite");
    ASSERT_EQ(graph_lite_save(g.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    graph_lite_graph* raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    const GraphPtr loaded(raw);
    expect_spent(loaded.get(), seed, last_node);
}

} // namespace
