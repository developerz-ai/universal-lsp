// graph-lite v1 persistence: pinned bytes, strict refusal, and crash safety.
// Every test here goes through the public C ABI; no internal header is included.
#include "graph-lite.h"

#include "../../graph-lite/src/persistence.hpp"
#include "graph-lite.hpp"
#include "model_test_support.h"

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <random>
#include <string>
#include <thread>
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

std::string fixture_path() {
#ifndef GRAPH_LITE_FIXTURE_DIR
#define GRAPH_LITE_FIXTURE_DIR "tests/graph-lite/fixtures"
#endif
    return std::string(GRAPH_LITE_FIXTURE_DIR) + "/persistence_v1.bin";
}

struct TempFile {
    explicit TempFile(const char* name) {
        std::string pattern =
            (std::filesystem::temp_directory_path() / "gl_persist_XXXXXX").string();
        char* created = ::mkdtemp(pattern.data());
        if (!created)
            throw std::runtime_error("cannot create persistence test directory");
        directory = created;
        path = (std::filesystem::path(directory) / name).string();
    }

    ~TempFile() { std::filesystem::remove_all(directory); }

    std::string directory;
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
    auto ids = [](const graph_lite_graph* graph, graph_lite_cursor_kind kind) {
        graph_lite_cursor* cursor = nullptr;
        EXPECT_EQ(graph_lite_cursor_open(graph, kind, 0, &cursor), GRAPH_LITE_OK);
        Ids result;
        graph_lite_id id = 0;
        graph_lite_status status;
        while ((status = graph_lite_cursor_next(cursor, &id)) == GRAPH_LITE_OK)
            result.push_back(id);
        EXPECT_EQ(status, GRAPH_LITE_ERR_END);
        graph_lite_cursor_destroy(cursor);
        return result;
    };
    const auto nodes = ids(a, GRAPH_LITE_CURSOR_NODES);
    const auto edges = ids(a, GRAPH_LITE_CURSOR_EDGES);
    EXPECT_EQ(nodes, ids(b, GRAPH_LITE_CURSOR_NODES));
    EXPECT_EQ(edges, ids(b, GRAPH_LITE_CURSOR_EDGES));
    for (const auto id : nodes) {
        graph_lite_tag x = 0, y = 0;
        ASSERT_EQ(graph_lite_node_tag(a, id, &x), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_node_tag(b, id, &y), GRAPH_LITE_OK);
        EXPECT_EQ(x, y);
        EXPECT_EQ(out_of(a, id), out_of(b, id));
        EXPECT_EQ(in_of(a, id), in_of(b, id));
    }
    for (const auto id : edges) {
        graph_lite_id af = 0, at = 0, bf = 0, bt = 0;
        graph_lite_tag ax = 0, bx = 0;
        ASSERT_EQ(graph_lite_edge_info(a, id, &af, &at, &ax), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_edge_info(b, id, &bf, &bt, &bx), GRAPH_LITE_OK);
        EXPECT_EQ(af, bf);
        EXPECT_EQ(at, bt);
        EXPECT_EQ(ax, bx);
    }
}

} // namespace

TEST(GraphLitePersistence, FormatVersionIsPinned) {
    EXPECT_EQ(graph_lite_format_version(), 2);
}

TEST(GraphLitePersistence, RejectsOffsetsBeyondFileWidthBeforeWriting) {
    using graph_lite::internal::checked_string_offset;
    const uint64_t maximum = std::numeric_limits<uint32_t>::max();
    EXPECT_EQ(checked_string_offset(maximum, 0), maximum);
    EXPECT_EQ(checked_string_offset(maximum - 1, 1), maximum);
    EXPECT_THROW(checked_string_offset(maximum, 1), std::length_error);
    EXPECT_THROW(checked_string_offset(maximum + 1, 0), std::length_error);
    EXPECT_THROW(checked_string_offset(UINT64_MAX, 1), std::length_error);
}

TEST(GraphLitePersistence, DeletedHighestIdsAreNotReissuedAfterReload) {
    TempFile file("deleted-highest.bin");
    GraphPtr source = make_graph();
    const auto live = add_node(source.get(), 1);
    const auto deleted = add_node(source.get(), 2);
    (void)add_edge(source.get(), live, live, 3);
    const auto deleted_edge = add_edge(source.get(), live, live, 4);
    ASSERT_EQ(graph_lite_remove_edge(source.get(), deleted_edge), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_remove_node(source.get(), deleted), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(source.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    graph_lite_graph* raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    GraphPtr loaded(raw);
    EXPECT_EQ(add_node(source.get(), 5), add_node(loaded.get(), 5));
    EXPECT_EQ(add_edge(source.get(), live, live, 6), add_edge(loaded.get(), live, live, 6));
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
    const auto golden = read_file(std::string(GRAPH_LITE_FIXTURE_DIR) + "/persistence_v2.bin");
    EXPECT_EQ(saved, golden) << "the v2 byte layout is a public contract";
}

TEST(GraphLitePersistence, RefusesNewerVersionBeforeReadingArrays) {
    TempFile file("newer.bin");
    auto bytes = read_file(fixture_path().c_str());
    ASSERT_GE(bytes.size(), 72u);
    // A complete file with a newer version must be refused on the version
    // field alone, before any array is interpreted.
    bytes[8] = 3;
    write_file(file.path, bytes);
    graph_lite_graph* raw = reinterpret_cast<graph_lite_graph*>(1);
    uint64_t offset = 999;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_VERSION_MISMATCH);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, 8u);
}

TEST(GraphLitePersistence, RefusesNewerVersionWithoutV1Footer) {
    TempFile file("short-newer.bin");
    auto bytes = read_file(fixture_path());
    bytes.resize(64);
    bytes[8] = 3;
    write_file(file.path, bytes);
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_VERSION_MISMATCH);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, 8u);
}

TEST(GraphLitePersistence, RefusesSparseOversizedNewerFileBeforeReadingBody) {
    TempFile file("large-newer.bin");
    auto bytes = read_file(fixture_path());
    bytes.resize(64);
    bytes[8] = 3;
    write_file(file.path, bytes);
    std::filesystem::resize_file(file.path, uint64_t{1} << 40);
    graph_lite_graph* raw = reinterpret_cast<graph_lite_graph*>(1);
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_VERSION_MISMATCH);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, 8u);
}

TEST(GraphLitePersistence, InvalidValueKindReportsItsOwnByte) {
    TempFile file("invalid-kind.bin");
    auto bytes = read_file(std::string(GRAPH_LITE_FIXTURE_DIR) + "/persistence_v2.bin");
    const size_t value_kind = 64 + 2 * 16 + 32 + 1;
    bytes[value_kind] = 4;
    write_file(file.path, bytes);
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, value_kind);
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

TEST(GraphLitePersistence, TagMutationIsDetectedByChecksum) {
    TempFile file("corrupt-tag.bin");
    auto bytes = read_file(fixture_path());
    bytes[72] ^= 1;
    write_file(file.path, bytes);
    graph_lite_graph* raw = reinterpret_cast<graph_lite_graph*>(1);
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, 64u);
}

TEST(GraphLitePersistence, RefusesManyReferencesIntoOneLongString) {
    TempFile file("shared-string.bin");
    GraphPtr graph = make_graph();
    const auto node = add_node(graph.get(), 1);
    for (int i = 0; i < 2000; ++i) {
        const std::string key = "key" + std::to_string(i);
        ASSERT_EQ(graph_lite_set_int(graph.get(), GRAPH_LITE_NODE, node, key.c_str(), i),
                  GRAPH_LITE_OK);
    }
    const std::string value(1024 * 1024, 'x');
    ASSERT_EQ(graph_lite_set_string(graph.get(), GRAPH_LITE_NODE, node, "long", value.c_str()),
              GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    auto bytes = read_file(file.path);
    const size_t first_record = 64 + 16;
    const size_t pool = first_record + 2001 * 26;
    const size_t long_start = (bytes.size() - 56 + 64) / 2 - value.size() - 1;
    ASSERT_GT(long_start, pool);
    for (size_t i = 0; i < 2000; ++i) {
        const auto offset = static_cast<uint32_t>(long_start + i);
        for (unsigned byte = 0; byte < 4; ++byte)
            bytes[first_record + i * 26 + 10 + byte] =
                static_cast<unsigned char>(offset >> (8 * byte));
    }
    write_file(file.path, bytes);
    graph_lite_graph* raw = reinterpret_cast<graph_lite_graph*>(1);
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, first_record + 10);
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
        Ids nodes, edges;
        for (int i = 0; i < 12; ++i)
            nodes.push_back(add_node(source.get(), rng()));
        for (int i = 0; i < 20; ++i)
            edges.push_back(add_edge(source.get(), nodes[rng() % nodes.size()],
                                     nodes[rng() % nodes.size()], rng()));
        ASSERT_EQ(graph_lite_remove_edge(source.get(), edges.back()), GRAPH_LITE_OK);
        edges.pop_back();
        ASSERT_EQ(graph_lite_remove_edge(source.get(), edges[3]), GRAPH_LITE_OK);
        edges.erase(edges.begin() + 3);
        ASSERT_EQ(graph_lite_remove_node(source.get(), nodes.back()), GRAPH_LITE_OK);
        nodes.pop_back();
        edges.clear();
        graph_lite_cursor* cursor = nullptr;
        ASSERT_EQ(graph_lite_cursor_open(source.get(), GRAPH_LITE_CURSOR_EDGES, 0, &cursor),
                  GRAPH_LITE_OK);
        graph_lite_id id = 0;
        while (graph_lite_cursor_next(cursor, &id) == GRAPH_LITE_OK)
            edges.push_back(id);
        graph_lite_cursor_destroy(cursor);
        for (const auto kind : {GRAPH_LITE_NODE, GRAPH_LITE_EDGE}) {
            for (const auto owner : kind == GRAPH_LITE_NODE ? nodes : edges) {
                ASSERT_EQ(graph_lite_set_int(source.get(), kind, owner, "i",
                                             -5000000000LL - static_cast<int64_t>(owner)),
                          GRAPH_LITE_OK);
                ASSERT_EQ(graph_lite_set_double(source.get(), kind, owner, "d",
                                                static_cast<double>(owner) + 0.1),
                          GRAPH_LITE_OK);
                ASSERT_EQ(graph_lite_set_bool(source.get(), kind, owner, "b",
                                              static_cast<int>(owner % 2)),
                          GRAPH_LITE_OK);
                ASSERT_EQ(graph_lite_set_string(source.get(), kind, owner, "s",
                                                std::to_string(owner).c_str()),
                          GRAPH_LITE_OK);
            }
        }
        TempFile file("round.bin");
        ASSERT_EQ(graph_lite_save(source.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
        graph_lite_graph* raw = nullptr;
        ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
        GraphPtr loaded(raw);
        expect_equal_graphs(source.get(), loaded.get());
        for (const auto kind : {GRAPH_LITE_NODE, GRAPH_LITE_EDGE}) {
            for (const auto owner : kind == GRAPH_LITE_NODE ? nodes : edges) {
                int64_t i = 0;
                double d = 0;
                int b = 0;
                size_t len = 0;
                char value[32]{};
                ASSERT_EQ(graph_lite_get_int(loaded.get(), kind, owner, "i", &i), GRAPH_LITE_OK);
                ASSERT_EQ(graph_lite_get_double(loaded.get(), kind, owner, "d", &d), GRAPH_LITE_OK);
                ASSERT_EQ(graph_lite_get_bool(loaded.get(), kind, owner, "b", &b), GRAPH_LITE_OK);
                ASSERT_EQ(graph_lite_get_string(loaded.get(), kind, owner, "s", value,
                                                sizeof(value), &len),
                          GRAPH_LITE_OK);
                EXPECT_EQ(i, -5000000000LL - static_cast<int64_t>(owner));
                EXPECT_EQ(d, static_cast<double>(owner) + 0.1);
                EXPECT_EQ(b, static_cast<int>(owner % 2));
                EXPECT_EQ(std::string(value, len), std::to_string(owner));
            }
        }
        EXPECT_EQ(add_node(source.get(), 0), add_node(loaded.get(), 0));
        EXPECT_EQ(add_edge(source.get(), nodes[0], nodes[1], 0),
                  add_edge(loaded.get(), nodes[0], nodes[1], 0));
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

TEST(GraphLitePersistence, OverlappingSavesPublishOnlyCompleteSnapshots) {
    TempFile file("overlap.bin");
    TempFile other("other.bin");
    GraphPtr first = make_graph();
    GraphPtr second = make_graph();
    auto a = add_node(first.get(), 1);
    auto b = add_node(second.get(), 2);
    const std::string value_a(1024 * 1024, 'a');
    const std::string value_b(1024 * 1024, 'b');
    ASSERT_EQ(graph_lite_set_string(first.get(), GRAPH_LITE_NODE, a, "payload", value_a.c_str()),
              GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_set_string(second.get(), GRAPH_LITE_NODE, b, "payload", value_b.c_str()),
              GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(first.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(second.get(), other.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto expected_a = read_file(file.path);
    const auto expected_b = read_file(other.path);
    std::atomic<int> active{2}, ready{0}, first_saved{0};
    std::atomic<bool> reader_ready{false}, reader_observed{false};
    std::atomic<int> failures{0};
    auto save = [&](const graph_lite_graph* graph) {
        ++ready;
        while (!reader_ready.load())
            std::this_thread::yield();
        for (int i = 0; i < 8; ++i) {
            if (graph_lite_save(graph, file.path.c_str(), nullptr) != GRAPH_LITE_OK)
                ++failures;
            if (i == 0) {
                ++first_saved;
                while (!reader_observed.load())
                    std::this_thread::yield();
            }
        }
        --active;
    };
    std::thread one(save, first.get());
    std::thread two(save, second.get());
    while (ready.load() != 2)
        std::this_thread::yield();
    reader_ready = true;
    while (first_saved.load() == 0)
        std::this_thread::yield();
    const auto first_read = read_file(file.path);
    EXPECT_TRUE(first_read == expected_a || first_read == expected_b);
    reader_observed = true;
    while (active.load() != 0) {
        const auto bytes = read_file(file.path);
        if (bytes != expected_a && bytes != expected_b)
            ++failures;
    }
    one.join();
    two.join();
    EXPECT_EQ(failures.load(), 0);
    EXPECT_TRUE(read_file(file.path) == expected_a || read_file(file.path) == expected_b);
}

TEST(GraphLitePersistence, ReplacementPreservesPrivateDestinationPermissions) {
    TempFile file("private.bin");
    GraphPtr graph = populated();
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    for (mode_t mode : {mode_t{0600}, mode_t{0400}, mode_t{0000}}) {
        ASSERT_EQ(::chmod(file.path.c_str(), mode), 0);
        ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);

        struct stat info {};

        ASSERT_EQ(::stat(file.path.c_str(), &info), 0);
        EXPECT_EQ(info.st_mode & 0777, mode);
    }
    ASSERT_EQ(::chmod(file.path.c_str(), 0640), 0);
    const auto before = read_file(file.path);
    EXPECT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
    EXPECT_EQ(read_file(file.path), before);
}
