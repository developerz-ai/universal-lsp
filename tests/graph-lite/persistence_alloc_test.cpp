// Saving and loading under allocation refusal: whichever allocation is refused,
// the call answers with a status, the destination holds the old file, no
// staging entry stays beside it, and no descriptor or mapping outlives the
// call. Its own binary: alloc_probe.hpp overrides operator new process-wide.
#include "graph-lite.h"

#include "alloc_probe.hpp"
#include "graph_dump.hpp"
#include "model_test_support.h"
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

} // namespace
