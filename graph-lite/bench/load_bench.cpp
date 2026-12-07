// Warm-load benchmark for persistence format v2: build a 1M-node, 5M-edge
// graph, save it once, then time loads from the page cache — map, checksum
// every byte, structural checks, point the base arrays into the mapping.
// Prints measurements; asserts nothing about them.
//
// Build and run (release preset, RelWithDebInfo):
//   cmake --preset release && cmake --build --preset release --target graph_lite_load_bench
//   ./build/release/graph-lite/graph_lite_load_bench [parent-dir]
//
// The image goes in a fresh directory this run creates under parent-dir (default:
// the system temp directory), so no existing file is ever replaced or deleted.
#include "graph-lite.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

constexpr uint64_t kNodes = 1000000;
constexpr uint64_t kEdges = 5000000;
constexpr int kRuns = 9;
constexpr uint64_t kSeed = 12345;

using Clock = std::chrono::steady_clock;

int fail(const char* what, graph_lite_status status) {
    std::fprintf(stderr, "load_bench: %s: %s\n", what, graph_lite_status_string(status));
    return 1;
}

// A directory nobody else has written into: create_directory succeeds only for
// a name that did not exist, so the image inside it cannot collide, and it is
// made owner-only at once (graph_lite_save refuses a group-writable one).
std::filesystem::path fresh_dir(const std::filesystem::path& parent) {
    std::random_device entropy;
    for (int attempt = 0; attempt < 16; ++attempt) {
        auto dir = parent / ("graph_lite_load_bench_" + std::to_string(entropy()));
        if (std::filesystem::create_directory(dir)) {
            std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
            return dir;
        }
    }
    throw std::filesystem::filesystem_error("no fresh directory", parent,
                                            std::make_error_code(std::errc::file_exists));
}

// Removes what the run created — its image, then its directory if empty — on
// every exit path, failures included. Never recursive: anything else found in
// the directory is not ours to delete.
struct RemoveOnExit {
    std::filesystem::path dir;
    std::filesystem::path image;

    RemoveOnExit(std::filesystem::path d, std::filesystem::path i)
        : dir(std::move(d)), image(std::move(i)) {}

    RemoveOnExit(const RemoveOnExit&) = delete;
    RemoveOnExit& operator=(const RemoveOnExit&) = delete;
    RemoveOnExit(RemoveOnExit&&) = delete;
    RemoveOnExit& operator=(RemoveOnExit&&) = delete;

    ~RemoveOnExit() {
        std::error_code ignored; // best effort: a leftover temp dir is not worth a crash
        std::filesystem::remove(image, ignored);
        std::filesystem::remove(dir, ignored);
    }
};

int run(int argc, char** argv) {
    const std::filesystem::path dir = fresh_dir(argc > 1 ? std::filesystem::path(argv[1])
                                                         : std::filesystem::temp_directory_path());
    const std::string path = (dir / "load_bench.bin").string();
    const RemoveOnExit cleanup{dir, path};
    graph_lite_graph* g = nullptr;
    if (const auto s = graph_lite_graph_create(&g); s != GRAPH_LITE_OK)
        return fail("create", s);
    std::mt19937_64 rng(kSeed);
    std::vector<graph_lite_id> nodes(kNodes);
    for (auto& id : nodes)
        if (const auto s = graph_lite_add_node(g, rng() % 16, &id); s != GRAPH_LITE_OK)
            return fail("add_node", s);
    for (uint64_t i = 0; i < kEdges; ++i) {
        graph_lite_id edge = 0;
        const auto s =
            graph_lite_add_edge(g, nodes[rng() % kNodes], nodes[rng() % kNodes], rng() % 8, &edge);
        if (s != GRAPH_LITE_OK)
            return fail("add_edge", s);
    }
    uint64_t size = 0;
    if (const auto s = graph_lite_save(g, path.c_str(), &size); s != GRAPH_LITE_OK)
        return fail("save", s);
    graph_lite_graph_destroy(g);

    std::vector<double> ms;
    for (int run = 0; run <= kRuns; ++run) { // run 0 warms the page cache
        graph_lite_graph* loaded = nullptr;
        const auto start = Clock::now();
        const auto s = graph_lite_load(path.c_str(), &loaded, nullptr);
        const auto stop = Clock::now();
        if (s != GRAPH_LITE_OK)
            return fail("load", s);
        graph_lite_graph_destroy(loaded);
        if (run > 0)
            ms.push_back(std::chrono::duration<double, std::milli>(stop - start).count());
    }
    std::sort(ms.begin(), ms.end());
    std::printf("file: %" PRIu64 " bytes, %" PRIu64 " nodes, %" PRIu64 " edges\n", size, kNodes,
                kEdges);
    std::printf("warm load: min %.1f ms, median %.1f ms, max %.1f ms (%d runs)\n", ms.front(),
                ms[ms.size() / 2], ms.back(), kRuns);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) { // a filesystem failure: say which, and stop
        std::fprintf(stderr, "load_bench: %s\n", error.what());
        return 1;
    }
}
