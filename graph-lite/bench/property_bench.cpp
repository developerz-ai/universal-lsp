// Deterministic benchmark of typed properties: writing them, freezing them in a
// snapshot, saving and loading them — the property rows of
// docs/graph-lite/benchmark.md. Fixed sizes, wall-clock timings only; it asserts
// nothing about them. Count one entry point's instructions with
//   valgrind --tool=callgrind --toggle-collect='graph_lite_snapshot'
//
// Build and run (release preset, RelWithDebInfo):
//   cmake --preset release && cmake --build --preset release --target graph_lite_property_bench
//   ./build/release/graph-lite/graph_lite_property_bench [nodes]
//
// Every node carries a string of its own, a string shared by a thousand others
// and an int. POSIX only, like the mkdtemp it relies on.
#include "graph-lite.h"

#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

using Clock = std::chrono::steady_clock;

void must(graph_lite_status status, const char* what) {
    if (status != GRAPH_LITE_OK) {
        std::fprintf(stderr, "property_bench: %s returned %s\n", what,
                     graph_lite_status_string(status));
        std::exit(1);
    }
}

// Times fn and prints its row.
template <typename Fn>
void row(const char* name, Fn&& fn) {
    const auto start = Clock::now();
    fn();
    const std::chrono::duration<double, std::milli> took = Clock::now() - start;
    std::printf("%-26s %10.1f ms\n", name, took.count());
}

} // namespace

int main(int argc, char** argv) {
    const uint64_t nodes = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 200000;
    std::string dir =
        (std::filesystem::temp_directory_path() / "graph_lite_property_bench_XXXXXX").string();
    if (::mkdtemp(dir.data()) == nullptr) {
        std::perror("property_bench: mkdtemp");
        return 1;
    }
    const std::string path = dir + "/properties.bin";
    std::printf("graph-lite property bench: %llu nodes, 3 properties each\n",
                static_cast<unsigned long long>(nodes));

    graph_lite_graph* g = nullptr;
    must(graph_lite_graph_create(&g), "create");
    for (uint64_t i = 0; i < nodes; ++i) {
        graph_lite_id id = 0;
        must(graph_lite_add_node(g, i % 8, &id), "add node");
    }
    row("set_properties", [&] {
        for (uint64_t i = 1; i <= nodes; ++i) {
            const std::string own = "node number " + std::to_string(i);
            const std::string shared = "group " + std::to_string(i % (nodes / 1000 + 1));
            must(graph_lite_set_string(g, GRAPH_LITE_NODE, i, "label", own.c_str()), "label");
            must(graph_lite_set_string(g, GRAPH_LITE_NODE, i, "group", shared.c_str()), "group");
            must(graph_lite_set_int(g, GRAPH_LITE_NODE, i, "weight", static_cast<int64_t>(i)),
                 "weight");
        }
    });
    graph_lite_graph* snapshot = nullptr;
    row("snapshot_after_write", [&] { must(graph_lite_snapshot(g, &snapshot), "snapshot"); });
    row("snapshot_destroy", [&] {
        must(graph_lite_set_int(g, GRAPH_LITE_NODE, 1, "weight", 0), "write"); // drops the cache
        graph_lite_graph_destroy(snapshot);
    });
    uint64_t size = 0;
    row("save", [&] { must(graph_lite_save(g, path.c_str(), &size), "save"); });
    graph_lite_graph* loaded = nullptr;
    row("load", [&] { must(graph_lite_load(path.c_str(), &loaded, nullptr), "load"); });
    std::printf("file: %llu bytes\n", static_cast<unsigned long long>(size));
    graph_lite_graph_destroy(loaded);
    graph_lite_graph_destroy(g);
    (void)::unlink(path.c_str());
    (void)::rmdir(dir.c_str());
    return 0;
}
