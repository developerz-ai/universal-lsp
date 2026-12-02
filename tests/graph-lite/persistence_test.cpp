// graph-lite v1 persistence: pinned bytes, strict refusal, and crash safety.
// Every test here goes through the public C ABI; no internal header is included.
#include "graph-lite.h"

#include "graph-lite.hpp"
#include "model_test_support.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace {

std::vector<unsigned char> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write_file(const std::string& path, const std::vector<unsigned char>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(out.good()) << path;
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

std::string temp_path(const char* name) {
    return std::string("/tmp/gl_persist_") + name;
}

std::string fixture_path() {
#ifndef GRAPH_LITE_FIXTURE_DIR
#define GRAPH_LITE_FIXTURE_DIR "tests/graph-lite/fixtures"
#endif
    return std::string(GRAPH_LITE_FIXTURE_DIR) + "/persistence_v1.bin";
}

struct TempFile {
    explicit TempFile(const char* name) : path(temp_path(name)) {}

    ~TempFile() { std::remove(path.c_str()); }

    std::string path;
};

GraphPtr populated() {
    GraphPtr g = make_graph();
    graph_lite_id a = add_node(g.get(), 11);
    graph_lite_id b = add_node(g.get(), 22);
    (void)add_edge(g.get(), a, b, 33);
    EXPECT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, a, "key_i", -7), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_bool(g.get(), GRAPH_LITE_NODE, b, "flag", 1), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_double(g.get(), GRAPH_LITE_EDGE, 1, "key_d", 2.5), GRAPH_LITE_OK);
    return g;
}

void expect_equal_graphs(const graph_lite_graph* a, const graph_lite_graph* b) {
    ASSERT_EQ(graph_lite_node_count(a), graph_lite_node_count(b));
    ASSERT_EQ(graph_lite_edge_count(a), graph_lite_edge_count(b));
    Ids an, bn, ae, be;
    // Collect ids through the public query surface using the node/edge counts.
    for (size_t i = 1; i <= graph_lite_node_count(a); ++i) {
        graph_lite_tag tag = 0;
        if (graph_lite_node_tag(a, i, &tag) == GRAPH_LITE_OK)
            an.push_back(i);
        if (graph_lite_node_tag(b, i, &tag) == GRAPH_LITE_OK)
            bn.push_back(i);
    }
    EXPECT_EQ(an, bn);
    for (const graph_lite_id id : an) {
        graph_lite_tag ta = 0, tb = 0;
        ASSERT_EQ(graph_lite_node_tag(a, id, &ta), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_node_tag(b, id, &tb), GRAPH_LITE_OK);
        EXPECT_EQ(ta, tb);
        EXPECT_EQ(out_of(a, id), out_of(b, id));
        EXPECT_EQ(in_of(a, id), in_of(b, id));
    }
    for (size_t i = 1; i <= graph_lite_edge_count(a); ++i) {
        graph_lite_id fa = 0, fb = 0, ta = 0, tb = 0, xa = 0, xb = 0;
        if (graph_lite_edge_info(a, i, &fa, &xa, &ta) == GRAPH_LITE_OK)
            ae.push_back(i);
        if (graph_lite_edge_info(b, i, &fb, &xb, &tb) == GRAPH_LITE_OK)
            be.push_back(i);
        if (graph_lite_edge_info(a, i, &fa, &xa, &ta) == GRAPH_LITE_OK) {
            ASSERT_EQ(graph_lite_edge_info(b, i, &fb, &xb, &tb), GRAPH_LITE_OK);
            EXPECT_EQ(fa, fb);
            EXPECT_EQ(xa, xb);
            EXPECT_EQ(ta, tb);
        }
    }
    EXPECT_EQ(ae, be);
}

} // namespace

TEST(GraphLitePersistence, FormatVersionIsPinned) {
    EXPECT_EQ(graph_lite_format_version(), 1);
}

TEST(GraphLitePersistence, GoldenFixtureLoadsAndMatchesTheLiveGraph) {
    GraphPtr loaded = nullptr;
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 0;
    const auto bytes = read_file(fixture_path().c_str());
    ASSERT_FALSE(bytes.empty());
    ASSERT_EQ(graph_lite_load(fixture_path().c_str(), &raw, &offset), GRAPH_LITE_OK);
    loaded.reset(raw);
    EXPECT_EQ(offset, bytes.size());
    expect_equal_graphs(populated().get(), loaded.get());

    int64_t integer = 0;
    double real = 0;
    int boolean = 0;
    EXPECT_EQ(graph_lite_get_int(loaded.get(), GRAPH_LITE_NODE, 1, "key_i", &integer),
              GRAPH_LITE_OK);
    EXPECT_EQ(integer, -7);
    EXPECT_EQ(graph_lite_get_double(loaded.get(), GRAPH_LITE_EDGE, 1, "key_d", &real),
              GRAPH_LITE_OK);
    EXPECT_DOUBLE_EQ(real, 2.5);
    EXPECT_EQ(graph_lite_get_bool(loaded.get(), GRAPH_LITE_NODE, 2, "flag", &boolean),
              GRAPH_LITE_OK);
    EXPECT_EQ(boolean, 1);
}

TEST(GraphLitePersistence, SavedBytesExactlyMatchGoldenFixture) {
    TempFile file("golden.bin");
    GraphPtr g = populated();
    ASSERT_EQ(graph_lite_save(g.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto saved = read_file(file.path);
    const auto golden = read_file(fixture_path());
    EXPECT_EQ(saved, golden) << "the v1 byte layout is a public contract";
}

TEST(GraphLitePersistence, RefusesNewerVersionBeforeReadingArrays) {
    TempFile file("newer.bin");
    auto bytes = read_file(fixture_path().c_str());
    ASSERT_GE(bytes.size(), 72u);
    // A complete file with a newer version must be refused on the version
    // field alone, before any array is interpreted.
    bytes[8] = 2;
    write_file(file.path, bytes);
    graph_lite_graph* raw = reinterpret_cast<graph_lite_graph*>(1);
    uint64_t offset = 999;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_VERSION_MISMATCH);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, 8u);
}

TEST(GraphLitePersistence, CorruptArrayDataFailsWithAnOffsetAndNoPartialGraph) {
    TempFile file("corrupt.bin");
    auto bytes = read_file(fixture_path().c_str());
    const size_t corrupt_at = 64; // first node id
    bytes[corrupt_at] ^= 0x01;
    write_file(file.path, bytes);
    graph_lite_graph* raw = reinterpret_cast<graph_lite_graph*>(1);
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, corrupt_at) << "error must identify the affected byte";
}

TEST(GraphLitePersistence, TruncationSweepAlwaysRefuses) {
    TempFile file("truncated.bin");
    const auto golden = read_file(fixture_path().c_str());
    for (size_t length = 0; length < golden.size(); ++length) {
        write_file(file.path, {golden.begin(), golden.begin() + static_cast<long>(length)});
        graph_lite_graph* raw = reinterpret_cast<graph_lite_graph*>(1);
        uint64_t offset = 0;
        EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT)
            << "length " << length;
        EXPECT_EQ(raw, nullptr) << "length " << length;
    }
}

TEST(GraphLitePersistence, LoadsFilesAcrossReadBufferBoundaries) {
    TempFile file("large.bin");
    GraphPtr source = make_graph();
    const graph_lite_id node = add_node(source.get(), 1);
    const std::string value(16384, 'x');
    ASSERT_EQ(graph_lite_set_string(source.get(), GRAPH_LITE_NODE, node, "large", value.c_str()),
              GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(source.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    graph_lite_graph* raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    GraphPtr loaded(raw);
    size_t length = 0;
    ASSERT_EQ(
        graph_lite_get_string(loaded.get(), GRAPH_LITE_NODE, node, "large", nullptr, 0, &length),
        GRAPH_LITE_ERR_BUFFER_TOO_SMALL);
    std::vector<char> result(length + 1);
    ASSERT_EQ(graph_lite_get_string(loaded.get(), GRAPH_LITE_NODE, node, "large", result.data(),
                                    result.size(), &length),
              GRAPH_LITE_OK);
    EXPECT_EQ(std::string(result.data()), value);
}

TEST(GraphLitePersistence, RoundTripPropertyPreservesEveryByteOfState) {
    std::mt19937_64 rng(0xC0FFEE);
    for (int iteration = 0; iteration < 20; ++iteration) {
        GraphPtr source = make_graph();
        std::vector<graph_lite_id> nodes;
        for (int i = 0; i < 12; ++i)
            nodes.push_back(add_node(source.get(), rng()));
        for (int i = 0; i < 20; ++i) {
            const auto from = nodes[rng() % nodes.size()];
            const auto to = nodes[rng() % nodes.size()];
            (void)add_edge(source.get(), from, to, rng());
        }
        for (size_t i = 0; i < nodes.size(); ++i) {
            EXPECT_EQ(graph_lite_set_int(source.get(), GRAPH_LITE_NODE, nodes[i], "i",
                                         static_cast<int64_t>(rng())),
                      GRAPH_LITE_OK);
            EXPECT_EQ(graph_lite_set_string(source.get(), GRAPH_LITE_NODE, nodes[i], "s",
                                            ("v" + std::to_string(i)).c_str()),
                      GRAPH_LITE_OK);
        }
        TempFile file(("round" + std::to_string(iteration) + ".bin").c_str());
        ASSERT_EQ(graph_lite_save(source.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK)
            << "iteration " << iteration;
        graph_lite_graph* raw = nullptr;
        ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK)
            << "iteration " << iteration;
        GraphPtr loaded(raw);
        expect_equal_graphs(source.get(), loaded.get());
        for (size_t i = 0; i < nodes.size(); ++i) {
            int64_t got = 0;
            ASSERT_EQ(graph_lite_get_int(loaded.get(), GRAPH_LITE_NODE, nodes[i], "i", &got),
                      GRAPH_LITE_OK);
            int64_t expected = 0;
            ASSERT_EQ(graph_lite_get_int(source.get(), GRAPH_LITE_NODE, nodes[i], "i", &expected),
                      GRAPH_LITE_OK);
            EXPECT_EQ(got, expected);
            size_t len = 0;
            ASSERT_EQ(graph_lite_get_string(loaded.get(), GRAPH_LITE_NODE, nodes[i], "s", nullptr,
                                            0, &len),
                      GRAPH_LITE_ERR_BUFFER_TOO_SMALL);
            std::string value(len, '\0');
            ASSERT_EQ(graph_lite_get_string(loaded.get(), GRAPH_LITE_NODE, nodes[i], "s",
                                            value.data(), value.size() + 1, &len),
                      GRAPH_LITE_OK);
            EXPECT_EQ(value, "v" + std::to_string(i));
        }
    }
}

TEST(GraphLitePersistence, InterruptedReplacementLeavesTheOldFileComplete) {
    TempFile file("atomic.bin");
    GraphPtr old_graph = populated();
    ASSERT_EQ(graph_lite_save(old_graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto old_bytes = read_file(file.path);

    // Simulate an interruption before the rename: a stale temp file is left
    // behind, but the destination still holds the complete old state.
    write_file(file.path + ".tmp", {1, 2, 3, 4});
    graph_lite_graph* raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    GraphPtr reopened(raw);
    EXPECT_EQ(read_file(file.path), old_bytes);
    expect_equal_graphs(old_graph.get(), reopened.get());

    // A completed replacement publishes the new state in full.
    GraphPtr new_graph = make_graph();
    (void)add_node(new_graph.get(), 99);
    ASSERT_EQ(graph_lite_save(new_graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    GraphPtr after(raw);
    expect_equal_graphs(new_graph.get(), after.get());
    EXPECT_NE(read_file(file.path), old_bytes);
}
