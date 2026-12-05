#include "graph-lite.h"

#include "../../graph-lite/src/persistence.hpp"
#include "model_test_support.h"
#include "persistence_temp_file.h"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <latch>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace {
std::vector<unsigned char> read_file(const std::string& path) {
#ifdef _WIN32
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE file = CreateFileA(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        ADD_FAILURE() << path << ": CreateFile failed: " << GetLastError();
        return {};
    }
    std::vector<unsigned char> bytes;
    unsigned char buffer[16384];
    DWORD count = 0;
    BOOL ok;
    while ((ok = ReadFile(file, buffer, sizeof(buffer), &count, nullptr)) && count != 0)
        bytes.insert(bytes.end(), buffer, buffer + count);
    EXPECT_TRUE(ok) << path << ": ReadFile failed: " << GetLastError();
    EXPECT_TRUE(CloseHandle(file));
    return bytes;
#else
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
#endif
}

void write_file(const std::string& path, const std::vector<unsigned char>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(out.good()) << path;
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

std::string fixture_path() {
    return std::string(GRAPH_LITE_FIXTURE_DIR) + "/persistence_v1.bin";
}

void expect_corrupt(const std::string& path, uint64_t expected_offset) {
    graph_lite_graph* raw = reinterpret_cast<graph_lite_graph*>(1);
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, expected_offset);
}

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

Ids ids(const graph_lite_graph* graph, graph_lite_cursor_kind kind) {
    graph_lite_cursor* cursor = nullptr;
    EXPECT_EQ(graph_lite_cursor_open(graph, kind, 0, &cursor), GRAPH_LITE_OK);
    const std::unique_ptr<graph_lite_cursor, decltype(&graph_lite_cursor_destroy)> owned(
        cursor, graph_lite_cursor_destroy);
    Ids result;
    graph_lite_id id = 0;
    graph_lite_status status;
    while ((status = graph_lite_cursor_next(owned.get(), &id)) == GRAPH_LITE_OK)
        result.push_back(id);
    EXPECT_EQ(status, GRAPH_LITE_ERR_END);
    return result;
}

void expect_equal_graphs(const graph_lite_graph* a, const graph_lite_graph* b) {
    ASSERT_EQ(graph_lite_node_count(a), graph_lite_node_count(b));
    ASSERT_EQ(graph_lite_edge_count(a), graph_lite_edge_count(b));
    const auto nodes = ids(a, GRAPH_LITE_CURSOR_NODES), edges = ids(a, GRAPH_LITE_CURSOR_EDGES);
    ASSERT_EQ(nodes, ids(b, GRAPH_LITE_CURSOR_NODES));
    ASSERT_EQ(edges, ids(b, GRAPH_LITE_CURSOR_EDGES));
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
        EXPECT_EQ(std::tie(af, at, ax), std::tie(bf, bt, bx));
    }
}

// Keep property mutations checksum-valid so they reach structural validation.
void refresh_property_hashes(std::vector<unsigned char>& bytes, size_t start, size_t end) {
    const auto put_hash = [&](size_t offset, size_t from, size_t to) {
        uint64_t hash = 14695981039346656037ULL;
        for (size_t i = from; i < to; ++i)
            hash = (hash ^ bytes[i]) * 1099511628211ULL;
        for (unsigned i = 0; i < 8; ++i)
            bytes.at(offset + i) = static_cast<unsigned char>(hash >> (8 * i));
    };
    put_hash(bytes.size() - 24, start, end); // third section hash in the v1 footer
    put_hash(bytes.size() - 8, 0, bytes.size() - 8);
}
} // namespace

TEST(GraphLitePersistence, FormatVersionIsPinned) {
    EXPECT_EQ(graph_lite_format_version(), 1);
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

TEST(GraphLitePersistence, EmptyGraphsAndDeletedHighestIdsRoundTrip) {
    TempFile file("deleted-highest.bin");
    GraphPtr empty = make_graph();
    ASSERT_EQ(graph_lite_save(empty.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    graph_lite_graph* empty_raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &empty_raw, nullptr), GRAPH_LITE_OK);
    GraphPtr empty_loaded(empty_raw);
    expect_equal_graphs(empty.get(), empty_loaded.get());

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
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 0;
    const auto bytes = read_file(fixture_path().c_str());
    ASSERT_FALSE(bytes.empty());
    ASSERT_EQ(graph_lite_load(fixture_path().c_str(), &raw, &offset), GRAPH_LITE_OK);
    GraphPtr loaded(raw);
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
    const auto golden = read_file(fixture_path().c_str());
    EXPECT_EQ(saved, golden) << "the v1 byte layout is a public contract";
}

TEST(GraphLitePersistence, RefusesNewerVersionBeforeReadingArrays) {
    TempFile file("newer.bin");
    auto bytes = read_file(fixture_path().c_str());
    bytes[8] = 2;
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

TEST(GraphLitePersistence, InvalidValueKindReportsItsOwnByte) {
    TempFile file("invalid-kind.bin");
    auto bytes = read_file(fixture_path().c_str());
    const size_t properties = 64 + 2 * 16 + 32;
    const size_t value_kind = properties + 1;
    bytes.at(value_kind) = 4;
    refresh_property_hashes(bytes, properties, properties + 3 * 26);
    write_file(file.path, bytes);
    expect_corrupt(file.path, value_kind);
}

TEST(GraphLitePersistence, CorruptArrayDataFailsWithAnOffsetAndNoPartialGraph) {
    TempFile file("corrupt.bin");
    auto bytes = read_file(fixture_path().c_str());
    const size_t corrupt_at = 64; // first node id
    bytes[corrupt_at] ^= 0x01;
    write_file(file.path, bytes);
    expect_corrupt(file.path, corrupt_at);
}

TEST(GraphLitePersistence, TagMutationIsDetectedByChecksum) {
    TempFile file("corrupt-tag.bin");
    auto bytes = read_file(fixture_path());
    bytes[72] ^= 1;
    write_file(file.path, bytes);
    expect_corrupt(file.path, 72u);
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
    // The last property carries the long value just before the v1 footer.
    ASSERT_GT(bytes.size(), pool + value.size() + 1 + 56);
    const size_t long_start = bytes.size() - 56 - value.size() - 1;
    for (size_t i = 0; i < 2000; ++i) {
        const auto offset = static_cast<uint32_t>(long_start + i);
        for (unsigned byte = 0; byte < 4; ++byte)
            bytes[first_record + i * 26 + 10 + byte] =
                static_cast<unsigned char>(offset >> (8 * byte));
    }
    refresh_property_hashes(bytes, first_record, pool);
    write_file(file.path, bytes);
    expect_corrupt(file.path, first_record + 10);
}

TEST(GraphLitePersistence, TruncationSweepAlwaysRefuses) {
    TempFile file("truncated.bin");
    const auto golden = read_file(fixture_path().c_str());
    for (size_t length = 0; length < golden.size(); ++length) {
        write_file(file.path, {golden.begin(), golden.begin() + static_cast<long>(length)});
        SCOPED_TRACE(length);
        expect_corrupt(file.path, length);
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
        ASSERT_EQ(graph_lite_remove_edge(source.get(), edges[3]), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_remove_node(source.get(), nodes.back()), GRAPH_LITE_OK);
        nodes.pop_back();
        edges = ids(source.get(), GRAPH_LITE_CURSOR_EDGES);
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
    GraphPtr new_graph = make_graph();
    (void)add_node(new_graph.get(), 99);
#ifdef _WIN32
    HANDLE lock = CreateFileA(file.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(lock, INVALID_HANDLE_VALUE);
    EXPECT_EQ(graph_lite_save(new_graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
    ASSERT_TRUE(CloseHandle(lock));
    for (const auto& entry : std::filesystem::directory_iterator(file.directory))
        EXPECT_EQ(entry.path(), std::filesystem::path(file.path));
#else
    write_file(file.path + ".tmp", {1, 2, 3, 4});
#endif
    graph_lite_graph* raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    GraphPtr reopened(raw);
    EXPECT_EQ(read_file(file.path), old_bytes);
    expect_equal_graphs(old_graph.get(), reopened.get());
    ASSERT_EQ(graph_lite_save(new_graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    GraphPtr after(raw);
    expect_equal_graphs(new_graph.get(), after.get());
    EXPECT_NE(read_file(file.path), old_bytes);
}

#ifdef _WIN32
TEST(GraphLitePersistence, RefusesStagingAliasesBeforeCreatingEntries) {
    GraphPtr graph = populated();
    for (const char* alias : {"G123ABCD", "g123abcd", "G123ABCD."}) {
        SCOPED_TRACE(alias);
        TempFile file(alias);
        EXPECT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
        EXPECT_TRUE(std::filesystem::is_empty(file.directory));
    }
}
#endif

TEST(GraphLitePersistence, OverlappingSavesPublishOnlyCompleteSnapshots) {
    TempFile file("overlap.bin");
    TempFile other("other.bin");
    auto snapshot = [](char fill) {
        GraphPtr g = make_graph();
        const auto node = add_node(g.get());
        const std::string value(1024 * 1024, fill);
        EXPECT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, node, "payload", value.c_str()),
                  GRAPH_LITE_OK);
        return g;
    };
    GraphPtr first = snapshot('a'), second = snapshot('b');
    ASSERT_EQ(graph_lite_save(first.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(second.get(), other.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto expected_a = read_file(file.path);
    const auto expected_b = read_file(other.path);
    std::latch start{3}, first_saved{2}, reader_observed{1};
    std::atomic<int> active{2}, failures{0};
    auto save = [&](const graph_lite_graph* graph) {
        start.arrive_and_wait();
        for (int i = 0; i < 8; ++i) {
            if (graph_lite_save(graph, file.path.c_str(), nullptr) != GRAPH_LITE_OK)
                ++failures;
            if (i == 0) {
                first_saved.count_down();
                reader_observed.wait();
            }
        }
        --active;
    };
    std::thread one(save, first.get());
    std::thread two(save, second.get());
    start.arrive_and_wait();
    first_saved.wait();
    auto check_snapshot = [&] {
        const auto bytes = read_file(file.path);
        EXPECT_TRUE(bytes == expected_a || bytes == expected_b);
    };
    check_snapshot();
    reader_observed.count_down();
    while (active.load() != 0)
        check_snapshot();
    one.join();
    two.join();
    EXPECT_EQ(failures.load(), 0);
    check_snapshot();
}
#ifndef _WIN32
TEST(GraphLitePersistence, ReplacementPreservesPrivateDestinationPermissions) {
    TempFile file("private.bin");
    GraphPtr graph = populated();
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    for (mode_t mode : {mode_t{0600}, mode_t{0400}, mode_t{0000}}) {
        ASSERT_EQ(::chmod(file.path.c_str(), mode), 0);
        ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
        struct stat info;
        ASSERT_EQ(::stat(file.path.c_str(), &info), 0);
        EXPECT_EQ(info.st_mode & 0777, mode);
    }
    ASSERT_EQ(::chmod(file.path.c_str(), 0640), 0);
    const auto before = read_file(file.path);
    EXPECT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
    EXPECT_EQ(read_file(file.path), before);
}
#endif
