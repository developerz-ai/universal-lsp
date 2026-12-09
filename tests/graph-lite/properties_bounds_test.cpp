// Property storage stays proportional to the live cells under churn: write
// order never shifts a column, overwritten and orphaned strings are freed, keys
// nobody carries are dropped, and a removed owner's cells go with it at once.
// Counts and bytes, never wall time. Generic node/edge vocabulary only.
// Guard: scripts/lint/graph-lite-vocabulary.ts
#include "graph-lite.h"

#include "model_test_support.h"
#include "store.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <utility>

namespace {

using graph_lite::internal::Column;

uint64_t memory_of(const graph_lite_graph* g) {
    uint64_t bytes = 0;
    EXPECT_EQ(graph_lite_graph_memory_usage(g, &bytes), GRAPH_LITE_OK);
    return bytes;
}

// A key on one owner in ten, written in descending owner order and erased in
// ascending order: the column stays sparse and no write or erase moves the
// sorted run — each lands in O(1) in the pending buffer or marks in place.
TEST(PropertiesBounds, SparseColumnWritesNeverShift) {
    constexpr uint32_t kNodes = 200000;
    GraphPtr g = make_graph();
    Ids nodes;
    for (uint32_t i = 0; i < kNodes; ++i)
        nodes.push_back(add_node(g.get()));
    g->compact();
    for (uint32_t i = kNodes; i > 0; i -= 10) {
        ASSERT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, nodes[i - 1], "k", i),
                  GRAPH_LITE_OK);
        const Column* column = g->properties.column(GRAPH_LITE_NODE, "k");
        ASSERT_NE(column, nullptr);
        ASSERT_FALSE(column->dense());
        // Writes only ever append to pending; the run changes only in a rebuild,
        // which empties pending.
        ASSERT_TRUE(column->pending() == 0 ||
                    column->run_size() + column->pending() == column->count())
            << "owner " << i;
    }
    const Column* column = g->properties.column(GRAPH_LITE_NODE, "k");
    const uint64_t run = column->run_size();
    EXPECT_GT(run, 0u) << "a rebuild merged pending into the run";
    for (uint32_t i = 10; i <= kNodes; i += 10) {
        ASSERT_EQ(graph_lite_remove_property(g.get(), GRAPH_LITE_NODE, nodes[i - 1], "k"),
                  GRAPH_LITE_OK);
        ASSERT_EQ(column->run_size(), run) << "an erase shifted the run";
    }
    EXPECT_EQ(column->count(), 0u);
}

// Overwriting one owner's string with ever-new values keeps one live value.
TEST(PropertiesBounds, OverwrittenStringsAreFreed) {
    GraphPtr g = make_graph();
    const graph_lite_id node = add_node(g.get());
    const uint64_t before = memory_of(g.get());
    for (int i = 0; i < 10000; ++i) {
        const std::string value = std::to_string(i) + std::string(1024, 'v');
        ASSERT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, node, "s", value.c_str()),
                  GRAPH_LITE_OK);
    }
    EXPECT_LT(memory_of(g.get()) - before, 16u * 1024) << "overwrite history was retained";
}

// A fresh key set and erased each time leaves no key table or column behind.
TEST(PropertiesBounds, KeyChurnIsReclaimed) {
    GraphPtr g = make_graph();
    const graph_lite_id node = add_node(g.get());
    for (int i = 0; i < 20000; ++i) {
        const std::string key = "k" + std::to_string(i);
        ASSERT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, node, key.c_str(), i),
                  GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_remove_property(g.get(), GRAPH_LITE_NODE, node, key.c_str()),
                  GRAPH_LITE_OK);
    }
    EXPECT_LE(g->properties.key_count(), 2048u);
    EXPECT_LT(memory_of(g.get()), 512u * 1024);
}

// Removing an owner frees its property bytes in the same call — node, edge,
// and an edge that dies with its endpoint — with no later insertion.
TEST(PropertiesBounds, RemovalFreesPropertiesAtOnce) {
    constexpr std::size_t big = 1U << 20;
    const auto measure = [](std::size_t bytes, std::array<std::uint64_t, 4>& usage) {
        const std::string payload(bytes, 'b');
        GraphPtr g = make_graph();
        const graph_lite_id a = add_node(g.get());
        const graph_lite_id b = add_node(g.get());
        const graph_lite_id ab = add_edge(g.get(), a, b);
        const graph_lite_id ba = add_edge(g.get(), b, a);
        usage[0] = memory_of(g.get());
        ASSERT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, b, "s", (payload + "n").c_str()),
                  GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_EDGE, ab, "s", (payload + "e").c_str()),
                  GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_EDGE, ba, "s", (payload + "f").c_str()),
                  GRAPH_LITE_OK);
        usage[1] = memory_of(g.get());
        ASSERT_EQ(graph_lite_remove_edge(g.get(), ab), GRAPH_LITE_OK);
        usage[2] = memory_of(g.get());
        ASSERT_EQ(graph_lite_remove_node(g.get(), b), GRAPH_LITE_OK); // takes ba with it
        usage[3] = memory_of(g.get());
    };
    std::array<std::uint64_t, 4> small{}, large{};
    ASSERT_NO_FATAL_FAILURE(measure(64, small));
    ASSERT_NO_FATAL_FAILURE(measure(big, large));
    ASSERT_GT(large[1], large[0] + 3 * big);
    EXPECT_LT(large[2], small[2] + 2 * big + 4096) << "edge property kept";
    EXPECT_EQ(large[3], small[3]) << "node or incident edge property kept";
}

// Churn of sets, erases and owner removals against a model, across the
// rebuilds the churn itself triggers.
TEST(PropertiesBounds, ChurnMatchesModelAcrossRebuilds) {
    std::mt19937_64 rng(99);
    GraphPtr g = make_graph();
    Ids nodes;
    for (int i = 0; i < 300; ++i)
        nodes.push_back(add_node(g.get()));
    std::map<std::pair<graph_lite_id, std::string>, std::string> model;
    for (int step = 0; step < 30000; ++step) {
        const graph_lite_id node = nodes[rng() % nodes.size()];
        const std::string key = "k" + std::to_string(rng() % 12);
        switch (rng() % 8) {
        case 0: {
            const graph_lite_status st =
                graph_lite_remove_property(g.get(), GRAPH_LITE_NODE, node, key.c_str());
            EXPECT_EQ(st == GRAPH_LITE_OK, model.erase({node, key}) == 1);
            break;
        }
        case 1:
            if (rng() % 16 == 0) { // replace a node outright
                ASSERT_EQ(graph_lite_remove_node(g.get(), node), GRAPH_LITE_OK);
                std::erase_if(model, [node](const auto& kv) { return kv.first.first == node; });
                for (graph_lite_id& n : nodes)
                    if (n == node)
                        n = add_node(g.get());
            }
            break;
        default: {
            const std::string value = "v" + std::to_string(rng() % 64);
            ASSERT_EQ(
                graph_lite_set_string(g.get(), GRAPH_LITE_NODE, node, key.c_str(), value.c_str()),
                GRAPH_LITE_OK);
            model[{node, key}] = value;
        }
        }
    }
    for (const graph_lite_id node : nodes) {
        for (int k = 0; k < 12; ++k) {
            const std::string key = "k" + std::to_string(k);
            char buf[16] = {};
            size_t len = 0;
            const graph_lite_status st = graph_lite_get_string(g.get(), GRAPH_LITE_NODE, node,
                                                               key.c_str(), buf, sizeof buf, &len);
            const auto it = model.find({node, key});
            if (it == model.end()) {
                EXPECT_EQ(st, GRAPH_LITE_ERR_NOT_FOUND);
            } else {
                ASSERT_EQ(st, GRAPH_LITE_OK);
                EXPECT_EQ(std::string(buf), it->second);
            }
        }
    }
}

} // namespace
