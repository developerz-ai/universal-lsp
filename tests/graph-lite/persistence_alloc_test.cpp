// Saving and loading under allocation refusal: whichever allocation is refused,
// the call answers with a status, the destination holds the old file, no
// staging entry stays beside it, and no descriptor or mapping outlives the
// call. Its own binary: alloc_probe.hpp overrides operator new process-wide.
#include "graph-lite.h"

#include "alloc_probe.hpp"
#include "graph_dump.hpp"
#include "model_test_support.h"
#include "persistence_edge_ends.hpp"
#include "persistence_image.h"
#include "persistence_temp_file.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

using graph_lite_test::AllocProbe;
using graph_lite_test::dump;

constexpr int kMaxThreshold = 1000;

GraphPtr sample(int nodes) {
    GraphPtr g = make_graph();
    for (int i = 0; i < nodes; ++i) {
        const graph_lite_id id = add_node(g.get(), static_cast<graph_lite_tag>(i % 3));
        (void)add_edge(g.get(), id, 1, 4);
        EXPECT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, id, "name", "text"),
                  GRAPH_LITE_OK);
    }
    return g;
}

std::vector<char> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

size_t entries_in(const std::filesystem::path& directory) {
    return static_cast<size_t>(std::distance(std::filesystem::directory_iterator(directory),
                                             std::filesystem::directory_iterator()));
}

// What the process holds open on `path`'s account: descriptors, and mappings
// of the file. Zero where the system has no /proc to ask.
struct Held {
    size_t descriptors = 0;
    size_t mappings = 0;

    explicit Held(const std::string& path) {
#ifdef __linux__
        descriptors = entries_in("/proc/self/fd");
        std::ifstream maps("/proc/self/maps");
        for (std::string line; std::getline(maps, line);)
            mappings += line.find(path) != std::string::npos ? size_t{1} : size_t{0};
#else
        (void)path;
#endif
    }

    bool operator==(const Held&) const = default;
};

// Where there is no /proc to ask, a handle still open shows as a refused open
// for writing: a loaded file denies writers for as long as it is held (Windows).
bool writable_again(const std::string& path) {
    return std::fstream(path, std::ios::binary | std::ios::in | std::ios::out).is_open();
}

TEST(GraphLitePersistenceAlloc, RefusedSaveLeavesTheDirectoryAsItWas) {
    const GraphPtr graph = sample(20);
    const TempFile file("graph.bin");
    { // A destination to replace where replacing is supported; see persistence.md.
#ifndef _WIN32
        const GraphPtr old = sample(2);
        ASSERT_EQ(graph_lite_save(old.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
#endif
    }
    const std::vector<char> before = read_file(file.path);
    const size_t entries = entries_in(file.directory);
    const Held held(file.path);
    for (int threshold = 1; threshold <= kMaxThreshold; ++threshold) {
        graph_lite_status status = GRAPH_LITE_OK;
        {
            const AllocProbe::Scope scope(threshold);
            status = graph_lite_save(graph.get(), file.path.c_str(), nullptr);
        }
        ASSERT_EQ(Held(file.path), held) << "threshold " << threshold;
        if (status == GRAPH_LITE_OK) {
            EXPECT_GT(threshold, 5) << "too few allocations swept to mean anything";
            EXPECT_EQ(entries_in(file.directory), 1U);
            return;
        }
        ASSERT_EQ(status, GRAPH_LITE_ERR_OUT_OF_MEMORY) << "threshold " << threshold;
        ASSERT_EQ(entries_in(file.directory), entries) << "threshold " << threshold;
        ASSERT_EQ(read_file(file.path), before) << "threshold " << threshold;
    }
    FAIL() << "the save never succeeded";
}

size_t bytes_of_save(const graph_lite_graph* graph, const std::string& path) {
    const AllocProbe::Tally tally;
    EXPECT_EQ(graph_lite_save(graph, path.c_str(), nullptr), GRAPH_LITE_OK);
    return tally.total();
}

// String values are written from where the graph holds them: once into the
// strings section and once more into the file's image, never into a copy each.
TEST(GraphLitePersistenceAlloc, ASaveHoldsTwoCopiesOfItsTexts) {
    constexpr size_t kTexts = 16;
    constexpr size_t kLength = size_t{1} << 20;
    const GraphPtr graph = make_graph();
    for (size_t i = 0; i < kTexts; ++i) {
        const std::string text = std::to_string(i) + std::string(kLength, 't');
        ASSERT_EQ(graph_lite_set_string(graph.get(), GRAPH_LITE_NODE, add_node(graph.get()), "text",
                                        text.c_str()),
                  GRAPH_LITE_OK);
    }
    const TempFile file("texts.bin");
    EXPECT_LT(bytes_of_save(graph.get(), file.path), (2 * kTexts + 1) * kLength);
}

TEST(GraphLitePersistenceAlloc, RefusedLoadReleasesTheFile) {
    const GraphPtr graph = sample(20);
    const TempFile file("graph.bin");
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const Held held(file.path);
    for (int threshold = 1; threshold <= kMaxThreshold; ++threshold) {
        graph_lite_graph* raw = nullptr;
        graph_lite_status status = GRAPH_LITE_OK;
        {
            const AllocProbe::Scope scope(threshold);
            status = graph_lite_load(file.path.c_str(), &raw, nullptr);
        }
        if (status == GRAPH_LITE_OK) {
            EXPECT_GT(threshold, 5) << "too few allocations swept to mean anything";
            const GraphPtr loaded(raw);
            EXPECT_EQ(dump(loaded.get(), {"name"}), dump(graph.get(), {"name"}));
            return;
        }
        ASSERT_EQ(status, GRAPH_LITE_ERR_OUT_OF_MEMORY) << "threshold " << threshold;
        ASSERT_EQ(raw, nullptr) << "threshold " << threshold;
        ASSERT_EQ(Held(file.path), held) << "threshold " << threshold;
        ASSERT_TRUE(writable_again(file.path)) << "threshold " << threshold;
    }
    FAIL() << "the load never succeeded";
}

// A load that refuses the file, at the header or far past it, releases it too.
TEST(GraphLitePersistenceAlloc, CorruptLoadReleasesTheFile) {
    const GraphPtr graph = sample(20);
    const TempFile file("graph.bin");
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const std::vector<char> whole = read_file(file.path);
    const Held held(file.path);
    for (const size_t damaged : {size_t{0}, size_t{70}, whole.size() - 1}) {
        std::vector<char> bytes = whole;
        bytes[damaged] = static_cast<char>(bytes[damaged] ^ 1);
        {
            std::ofstream out(file.path, std::ios::binary | std::ios::trunc);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        graph_lite_graph* raw = nullptr;
        EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_ERR_CORRUPT)
            << "byte " << damaged;
        EXPECT_EQ(raw, nullptr);
        EXPECT_EQ(Held(file.path), held) << "byte " << damaged;
        EXPECT_TRUE(writable_again(file.path)) << "byte " << damaged;
    }
}

// The load's copy of every edge's two ends (8 bytes an edge) buys speed, not
// correctness. Refused, or never asked for because it would pass the cap, the
// same file loads to the same graph, and a damaged list is refused at the same
// element, checked against the file's own arrays.
TEST(GraphLitePersistenceAlloc, LoadDoesNotNeedItsEdgeEndCopy) {
    using graph_lite::internal::kEdgeEndCopyLimit;
    constexpr size_t kBudget = size_t{1} << 20;
    ASSERT_EQ(kEdgeEndCopyLimit, kBudget);
    constexpr size_t kEdges = kBudget / 8;
    constexpr size_t kCopyBytes = 8 * kEdges;
    GraphPtr graph = make_graph();
    Ids nodes;
    for (int i = 0; i < 50; ++i)
        nodes.push_back(add_node(graph.get(), static_cast<graph_lite_tag>(i % 3)));
    for (size_t e = 0; e < kEdges; ++e)
        (void)add_edge(graph.get(), nodes[e * 7 % 50], nodes[e * 13 % 50], e % 2);
    const TempFile file("graph.bin");
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);

    struct Loaded {
        graph_lite_status status = GRAPH_LITE_ERR_IO;
        uint64_t offset = 0;
        size_t bytes = 0; // total granted requests, not peak live bytes or mapped pages
        GraphPtr graph;
    };

    enum class Copy { normal, refused, over_the_cap };

    const auto load = [&](Copy copy, const std::string& path) {
        Loaded out;
        graph_lite_graph* raw = nullptr;
        const size_t shipped = kEdgeEndCopyLimit;
        if (copy == Copy::over_the_cap)
            kEdgeEndCopyLimit = kCopyBytes - 1;
        {
            // Nothing else a load of this file asks for comes near the copy.
            const AllocProbe::Ceiling ceiling(copy == Copy::refused ? kCopyBytes / 4
                                                                    : SIZE_MAX / 2);
            const AllocProbe::Tally tally;
            out.status = graph_lite_load(path.c_str(), &raw, &out.offset);
            out.bytes = tally.total();
        }
        kEdgeEndCopyLimit = shipped;
        out.graph.reset(raw);
        return out;
    };

    const Loaded with = load(Copy::normal, file.path);
    ASSERT_EQ(with.status, GRAPH_LITE_OK);
    EXPECT_GE(with.bytes, kCopyBytes) << "a copy of exactly the shipped cap is taken";
    for (const Copy copy : {Copy::refused, Copy::over_the_cap}) {
        const Loaded without = load(copy, file.path);
        ASSERT_EQ(without.status, GRAPH_LITE_OK) << "the load failed for want of its scratch";
        EXPECT_LT(without.bytes, kCopyBytes) << "the copy was made all the same";
        EXPECT_EQ(with.bytes - without.bytes, kCopyBytes);
        EXPECT_EQ(without.offset, with.offset);
        EXPECT_EQ(dump(without.graph.get(), {}), dump(graph.get(), {}));
    }

    // Damaged copies go to another file: `with` still maps this one, and
    // Windows refuses to rewrite a mapped file.
    const v2::Bytes original = v2::read_file(file.path);
    const TempFile damaged("damaged.bin");
    const Held held(damaged.path);
    for (const uint32_t kind : {v2::kOutNbr, v2::kInNbr, v2::kOutEdge, v2::kInEdge}) {
        v2::Image image = v2::parse(original);
        v2::Section& list = image.at(kind);
        list.set32(kEdges / 2, list.u32(kEdges / 2) + 1); // another node, or another edge
        v2::write_file(damaged.path, v2::build(image));
        const Loaded plain = load(Copy::normal, damaged.path);
        EXPECT_EQ(plain.status, GRAPH_LITE_ERR_CORRUPT) << "section " << kind;
        EXPECT_EQ(plain.graph, nullptr);
        EXPECT_EQ(plain.offset, v2::offset_of(original, kind) + 4 * (kEdges / 2))
            << "section " << kind;
        for (const Copy copy : {Copy::refused, Copy::over_the_cap}) {
            const Loaded without = load(copy, damaged.path);
            EXPECT_EQ(without.status, GRAPH_LITE_ERR_CORRUPT) << "section " << kind;
            EXPECT_EQ(without.offset, plain.offset) << "section " << kind;
            EXPECT_EQ(without.graph, nullptr);
            EXPECT_LT(without.bytes, kCopyBytes);
        }
        EXPECT_EQ(Held(damaged.path), held);
        EXPECT_TRUE(writable_again(damaged.path));
    }

    // Exercise real file sizes immediately below and above the production cap.
    ASSERT_EQ(graph_lite_remove_edge(graph.get(), kEdges), GRAPH_LITE_OK);
    for (const size_t edge_count : {kEdges - 1, kEdges + 1}) {
        SCOPED_TRACE(edge_count);
        if (edge_count > kEdges) {
            (void)add_edge(graph.get(), nodes[1], nodes[2], 0);
            (void)add_edge(graph.get(), nodes[3], nodes[4], 1);
        }
        const TempFile boundary("boundary.bin");
        ASSERT_EQ(graph_lite_save(graph.get(), boundary.path.c_str(), nullptr), GRAPH_LITE_OK);
        const Held before(boundary.path);
        {
            const Loaded loaded = load(Copy::normal, boundary.path);
            ASSERT_EQ(loaded.status, GRAPH_LITE_OK);
            EXPECT_EQ(graph_lite_edge_count(loaded.graph.get()), edge_count);
            if (edge_count < kEdges) {
                EXPECT_GE(loaded.bytes, kCopyBytes - 8);
            } else {
                EXPECT_LT(loaded.bytes, kCopyBytes / 2);
            }
            const TempFile again("again.bin");
            ASSERT_EQ(graph_lite_save(loaded.graph.get(), again.path.c_str(), nullptr),
                      GRAPH_LITE_OK);
            EXPECT_EQ(read_file(again.path), read_file(boundary.path));
        }
        EXPECT_EQ(Held(boundary.path), before);
        EXPECT_TRUE(writable_again(boundary.path));
    }
}

// A key is one string however many records name it. What a load keeps of a
// record beside its cell is a number, not an entry in a map.
TEST(GraphLitePersistenceAlloc, ALoadKeepsNoEntryPerRecord) {
    constexpr size_t kNodes = 60000;
    const auto bytes_of_load = [](bool properties) {
        const GraphPtr graph = make_graph();
        for (size_t i = 0; i < kNodes; ++i) {
            const graph_lite_id id = add_node(graph.get());
            if (properties) {
                EXPECT_EQ(graph_lite_set_int(graph.get(), GRAPH_LITE_NODE, id, "weight", 1),
                          GRAPH_LITE_OK);
            }
        }
        const TempFile file("keys.bin");
        EXPECT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
        const Held held(file.path);
        graph_lite_graph* raw = nullptr;
        size_t bytes = 0;
        graph_lite_status status = GRAPH_LITE_ERR_IO;
        {
            const AllocProbe::Tally tally;
            status = graph_lite_load(file.path.c_str(), &raw, nullptr);
            bytes = tally.total();
        }
        EXPECT_EQ(status, GRAPH_LITE_OK);
        {
            const GraphPtr loaded(raw);
            EXPECT_NE(loaded, nullptr);
            if (loaded && properties) {
                int64_t weight = 0;
                EXPECT_EQ(
                    graph_lite_get_int(loaded.get(), GRAPH_LITE_NODE, kNodes, "weight", &weight),
                    GRAPH_LITE_OK);
                EXPECT_EQ(weight, 1);
            }
        }
        EXPECT_EQ(Held(file.path), held);
        EXPECT_TRUE(writable_again(file.path));
        if (properties) {
            v2::Image image = v2::parse(v2::read_file(file.path));
            constexpr size_t kLastKind = 32 * (kNodes - 1) + 25;
            image.at(v2::kProperties).bytes.at(kLastKind) = 255;
            const v2::Bytes damaged = v2::build(image);
            v2::write_file(file.path, damaged);
            uint64_t offset = 0;
            size_t failed_bytes = 0;
            raw = nullptr;
            {
                const AllocProbe::Tally tally;
                status = graph_lite_load(file.path.c_str(), &raw, &offset);
                failed_bytes = tally.total();
            }
            const GraphPtr refused(raw);
            EXPECT_EQ(status, GRAPH_LITE_ERR_CORRUPT);
            EXPECT_EQ(refused, nullptr);
            EXPECT_EQ(offset, v2::offset_of(damaged, v2::kProperties) + kLastKind);
            EXPECT_LE(failed_bytes, bytes);
            EXPECT_EQ(Held(file.path), held);
            EXPECT_TRUE(writable_again(file.path));
        }
        return bytes;
    };
    // A dense column's 9 bytes an owner, twice (as the records land, as they
    // settle), the 16 of a row between the two, the pending rows of a column
    // before it is dense, and 4 bytes a record for its key.
    EXPECT_LT(bytes_of_load(true) - bytes_of_load(false), kNodes * 64);
}

} // namespace
