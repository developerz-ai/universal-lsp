// Warm-load benchmark for persistence format v2: build a 1M-node, 5M-edge
// graph, save it once, then time loads from the page cache — map, checksum
// every byte, structural checks, point the base arrays into the mapping.
// Prints measurements; asserts nothing about them.
//
// Build and run (release preset, RelWithDebInfo):
//   cmake --preset release && cmake --build --preset release --target graph_lite_load_bench
//   ./build/release/graph-lite/graph_lite_load_bench [path]
#include "graph-lite.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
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

} // namespace

int main(int argc, char** argv) {
    const std::string path = argc > 1 ? argv[1] : "graph_lite_load_bench.bin";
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
    std::remove(path.c_str());
    return 0;
}
