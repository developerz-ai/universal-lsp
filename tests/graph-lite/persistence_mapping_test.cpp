// A loaded graph's base arrays live in the file mapping. These tests hold the
// mapped graph to the same behaviour as one built in memory: identical bytes
// after identical mutations, across compactions that replace the mapped base
// with heap arrays, and independent of the file name after load.
#include "graph-lite.h"

#include "model_test_support.h"
#include "persistence_image.h"
#include "persistence_temp_file.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace {
using v2::Bytes;

Bytes saved(const graph_lite_graph* graph) {
    TempFile file("saved.bin");
    EXPECT_EQ(graph_lite_save(graph, file.path.c_str(), nullptr), GRAPH_LITE_OK);
    return v2::read_file(file.path);
}

GraphPtr load(const std::string& path) {
    graph_lite_graph* raw = nullptr;
    EXPECT_EQ(graph_lite_load(path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    return GraphPtr(raw);
}

GraphPtr random_graph(std::mt19937_64& rng, int nodes, int edges) {
    GraphPtr g = make_graph();
    Ids ids;
    for (int i = 0; i < nodes; ++i)
        ids.push_back(add_node(g.get(), rng() % 7));
    for (int i = 0; i < edges; ++i)
        add_edge(g.get(), ids[rng() % ids.size()], ids[rng() % ids.size()], rng() % 5);
    for (int i = 0; i < nodes; i += 3)
        EXPECT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, ids[static_cast<size_t>(i)], "k", i),
                  GRAPH_LITE_OK);
    return g;
}

// One random mutation, applied identically to both graphs. Ids are drawn from
// the shared counters, so both sides name the same entities.
void mutate(std::mt19937_64& rng, graph_lite_graph* a, graph_lite_graph* b) {
    const uint64_t nodes = graph_lite_node_count(a) + 64;
    const auto node = static_cast<graph_lite_id>(1 + rng() % nodes);
    const auto other = static_cast<graph_lite_id>(1 + rng() % nodes);
    switch (rng() % 6) {
    case 0: {
        const graph_lite_tag tag = rng() % 9;
        graph_lite_id x = 0, y = 0;
        ASSERT_EQ(graph_lite_add_node(a, tag, &x), graph_lite_add_node(b, tag, &y));
        ASSERT_EQ(x, y);
        break;
    }
    case 1:
    case 2: {
        graph_lite_id x = 0, y = 0;
        ASSERT_EQ(graph_lite_add_edge(a, node, other, 3, &x),
                  graph_lite_add_edge(b, node, other, 3, &y));
        ASSERT_EQ(x, y);
        break;
    }
    case 3: {
        const auto edge = static_cast<graph_lite_id>(1 + rng() % (graph_lite_edge_count(a) + 64));
        ASSERT_EQ(graph_lite_remove_edge(a, edge), graph_lite_remove_edge(b, edge));
        break;
    }
    case 4:
        ASSERT_EQ(graph_lite_remove_node(a, node), graph_lite_remove_node(b, node));
        break;
    default: {
        const std::string value = std::to_string(rng());
        ASSERT_EQ(graph_lite_set_string(a, GRAPH_LITE_NODE, node, "s", value.c_str()),
                  graph_lite_set_string(b, GRAPH_LITE_NODE, node, "s", value.c_str()));
        break;
    }
    }
}
#ifndef _WIN32
// A file other users may write is not trusted to stay as validated: it is
// copied, so rewriting it in place after the load changes no answer. (The
// caller's own private file is mapped; persist.h binds the caller instead.)
TEST(GraphLitePersistenceMapping, FileOthersCanWriteIsCopiedNotMapped) {
    std::mt19937_64 rng(11);
    GraphPtr source = random_graph(rng, 300, 900);
    TempFile file("shared.bin");
    ASSERT_EQ(graph_lite_save(source.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    std::filesystem::permissions(file.path, std::filesystem::perms::others_write,
                                 std::filesystem::perm_options::add);
    GraphPtr loaded = load(file.path);
    ASSERT_NE(loaded, nullptr);
    const Bytes before = saved(loaded.get());
    Bytes zeros = v2::read_file(file.path);
    std::fill(zeros.begin() + 64, zeros.end(), 0); // in place: same inode, same size
    {
        std::fstream out(file.path, std::ios::in | std::ios::out | std::ios::binary);
        out.write(reinterpret_cast<const char*>(zeros.data()),
                  static_cast<std::streamsize>(zeros.size()));
    }
    EXPECT_EQ(saved(loaded.get()), before);
}
#endif

} // namespace

TEST(GraphLitePersistenceMapping, LoadedGraphMutatesExactlyLikeTheInMemoryOne) {
    std::mt19937_64 rng(0x5EED);
    GraphPtr memory = random_graph(rng, 300, 900);
    TempFile file("mapped.bin");
    ASSERT_EQ(graph_lite_save(memory.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    GraphPtr mapped = load(file.path);
    ASSERT_EQ(saved(mapped.get()), saved(memory.get()));
    // Enough churn for several compactions, so the mapped base is replaced by
    // heap arrays mid-way and the graph keeps working.
    for (int round = 0; round < 6; ++round) {
        for (int i = 0; i < 1500; ++i)
            mutate(rng, memory.get(), mapped.get());
        SCOPED_TRACE(round);
        ASSERT_EQ(saved(mapped.get()), saved(memory.get()));
    }
}

TEST(GraphLitePersistenceMapping, LoadedGraphsAreIndependentOfEachOther) {
    std::mt19937_64 rng(7);
    GraphPtr source = random_graph(rng, 40, 120);
    TempFile file("shared.bin");
    ASSERT_EQ(graph_lite_save(source.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    GraphPtr one = load(file.path);
    GraphPtr two = load(file.path);
    ASSERT_EQ(graph_lite_remove_node(one.get(), 1), GRAPH_LITE_OK);
    add_node(one.get(), 99);
    EXPECT_EQ(saved(two.get()), saved(source.get()));
    EXPECT_NE(saved(one.get()), saved(source.get()));
}

#ifndef _WIN32
// The mapping holds the inode: a loaded graph survives its file being
// unlinked or replaced by a later save.
TEST(GraphLitePersistenceMapping, LoadedGraphOutlivesItsFileName) {
    std::mt19937_64 rng(11);
    GraphPtr source = random_graph(rng, 50, 200);
    TempFile file("gone.bin");
    ASSERT_EQ(graph_lite_save(source.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    GraphPtr mapped = load(file.path);
    GraphPtr other = random_graph(rng, 5, 5);
    ASSERT_EQ(graph_lite_save(other.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    EXPECT_EQ(saved(mapped.get()), saved(source.get()));
    ASSERT_TRUE(std::filesystem::remove(file.path));
    EXPECT_EQ(saved(mapped.get()), saved(source.get()));
}
#endif

// A snapshot of a loaded graph shares its mapped base: it keeps the mapping
// alive after the source graph is destroyed and after the source compacts
// that base away.
TEST(GraphLitePersistenceMapping, SnapshotKeepsTheMappedBaseAlive) {
    std::mt19937_64 rng(17);
    GraphPtr source = random_graph(rng, 300, 1200);
    TempFile file("shared.bin");
    ASSERT_EQ(graph_lite_save(source.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    GraphPtr mapped = load(file.path);
    graph_lite_graph* raw = nullptr;
    ASSERT_EQ(graph_lite_snapshot(mapped.get(), &raw), GRAPH_LITE_OK);
    GraphPtr snapshot(raw);
    for (int i = 0; i < 2000; ++i) // enough adds to compact the mapped base away
        (void)add_node(mapped.get(), 1);
    EXPECT_EQ(saved(snapshot.get()), saved(source.get()));
    mapped.reset();
    EXPECT_EQ(saved(snapshot.get()), saved(source.get()));
}

TEST(GraphLitePersistenceMapping, TraversalOverAMappedBaseMatchesMemory) {
    std::mt19937_64 rng(3);
    GraphPtr memory = random_graph(rng, 120, 500);
    TempFile file("walk.bin");
    ASSERT_EQ(graph_lite_save(memory.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    GraphPtr mapped = load(file.path);
    for (graph_lite_id node = 1; node <= 120; ++node) {
        EXPECT_EQ(out_of(mapped.get(), node), out_of(memory.get(), node));
        EXPECT_EQ(in_of(mapped.get(), node), in_of(memory.get(), node));
        uint64_t a = 0, b = 0;
        ASSERT_EQ(graph_lite_node_out_degree(mapped.get(), node, &a), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_node_out_degree(memory.get(), node, &b), GRAPH_LITE_OK);
        EXPECT_EQ(a, b);
    }
}
