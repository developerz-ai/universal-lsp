// Deterministic benchmark of batches, snapshots, walks and algorithms — the
// slice-04/05 rows of docs/graph-lite/benchmark.md. Fixed seed, fixed sizes,
// wall-clock timings only; it asserts nothing about them.
//
// Build and run (release preset, RelWithDebInfo):
//   cmake --preset release && cmake --build --preset release --target graph_lite_algo_bench
//   ./build/release/graph-lite/graph_lite_algo_bench [nodes] [edges]
//
// Single thread throughout: every rate below is per thread / per core.
#include "graph-lite.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void must(graph_lite_status status, const char* what) {
    if (status != GRAPH_LITE_OK) {
        std::printf("bench aborted: %s returned %s\n", what, graph_lite_status_string(status));
        std::abort();
    }
}

void row(const char* name, double ms, double units, const char* unit) {
    std::printf("%-26s %10.1f ms %12.1f M%s/s\n", name, ms, units / ms / 1e3, unit);
}

} // namespace

int main(int argc, char** argv) {
    const uint64_t nodes = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 1000000;
    const uint64_t edges = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 5000000;
    std::mt19937_64 rng(12345);
    std::printf("graph-lite algo bench: %llu nodes, %llu edges, seed 12345\n",
                static_cast<unsigned long long>(nodes), static_cast<unsigned long long>(edges));

    graph_lite_graph* g = nullptr;
    must(graph_lite_graph_create(&g), "create");
    graph_lite_id first_node = 0, first_edge = 0;
    must(graph_lite_reserve_node_ids(g, nodes, &first_node), "reserve nodes");
    must(graph_lite_reserve_edge_ids(g, edges, &first_edge), "reserve edges");

    auto start = Clock::now();
    graph_lite_batch* batch = nullptr;
    must(graph_lite_batch_create(&batch), "batch");
    for (uint64_t i = 0; i < nodes; ++i)
        must(graph_lite_batch_add_node(batch, first_node + i, i % 8), "batch node");
    for (uint64_t i = 0; i < edges; ++i)
        must(graph_lite_batch_add_edge(batch, first_edge + i, first_node + rng() % nodes,
                                       first_node + rng() % nodes, i % 4),
             "batch edge");
    row("batch_record", ms_since(start), static_cast<double>(edges), "edges");
    start = Clock::now();
    must(graph_lite_batch_apply(g, batch, nullptr), "apply");
    row("batch_apply_bulk", ms_since(start), static_cast<double>(edges), "edges");
    graph_lite_batch_destroy(batch);

    // An incremental batch on the built graph: 1000 nodes, 5000 edges.
    must(graph_lite_reserve_node_ids(g, 1000, &first_node), "reserve");
    must(graph_lite_reserve_edge_ids(g, 5000, &first_edge), "reserve");
    must(graph_lite_batch_create(&batch), "batch");
    for (uint64_t i = 0; i < 1000; ++i)
        must(graph_lite_batch_add_node(batch, first_node + i, 1), "batch node");
    for (uint64_t i = 0; i < 5000; ++i)
        must(graph_lite_batch_add_edge(batch, first_edge + i, first_node + i % 1000,
                                       1 + rng() % nodes, 1),
             "batch edge");
    start = Clock::now();
    must(graph_lite_batch_apply(g, batch, nullptr), "apply small");
    row("batch_apply_overlay_5k", ms_since(start), 5000.0, "edges");
    graph_lite_batch_destroy(batch);

    start = Clock::now();
    graph_lite_graph* snap = nullptr;
    must(graph_lite_snapshot(g, &snap), "snapshot");
    std::printf("%-26s %10.3f ms\n", "snapshot_after_write", ms_since(start));

    // Unbounded BFS from one node: every reachable edge is scanned once.
    uint64_t scanned = 0;
    start = Clock::now();
    graph_lite_traversal* walk = nullptr;
    must(graph_lite_traversal_open(snap, 1, GRAPH_LITE_WALK_BREADTH_FIRST, GRAPH_LITE_WALK_FORWARD,
                                   0, 0, 0, 0, UINT64_MAX, UINT64_MAX, &walk),
         "bfs");
    const double bfs_ms = ms_since(start);
    for (graph_lite_id id = 0; graph_lite_traversal_next(walk, &id) == GRAPH_LITE_OK;) {
        uint64_t degree = 0;
        must(graph_lite_node_out_degree(snap, id, &degree), "degree");
        scanned += degree;
    }
    graph_lite_traversal_destroy(walk);
    row("bfs_traversal", bfs_ms, static_cast<double>(scanned), "edges");

    const graph_lite_id origin = 1;
    uint64_t reach = 0;
    start = Clock::now();
    must(graph_lite_k_hop_count(snap, nullptr, GRAPH_LITE_WALK_FORWARD, &origin, 1, UINT32_MAX,
                                &reach),
         "reach");
    row("reach_direction_optimizing", ms_since(start), static_cast<double>(scanned), "edges");

    const uint64_t count = graph_lite_node_count(snap);
    std::vector<graph_lite_id> ids(count), labels(count);
    std::vector<float> scores(count);
    uint64_t written = 0, groups = 0;
    start = Clock::now();
    must(graph_lite_pagerank(snap, nullptr, 0.85, 20, 0.0, nullptr, 0, ids.data(), scores.data(),
                             count, &written),
         "pagerank");
    std::printf("%-26s %10.1f ms\n", "pagerank_20_iterations", ms_since(start));
    start = Clock::now();
    must(graph_lite_scc(snap, nullptr, ids.data(), labels.data(), count, &written, &groups), "scc");
    std::printf("%-26s %10.1f ms  (%llu components)\n", "scc", ms_since(start),
                static_cast<unsigned long long>(groups));
    start = Clock::now();
    must(graph_lite_wcc(snap, nullptr, ids.data(), labels.data(), count, &written, &groups), "wcc");
    std::printf("%-26s %10.1f ms  (%llu components)\n", "wcc", ms_since(start),
                static_cast<unsigned long long>(groups));
    start = Clock::now();
    must(graph_lite_label_propagation(snap, nullptr, 10, ids.data(), labels.data(), count, &written,
                                      &groups),
         "lpa");
    std::printf("%-26s %10.1f ms  (%llu communities)\n", "label_propagation_10", ms_since(start),
                static_cast<unsigned long long>(groups));

    start = Clock::now();
    must(graph_lite_compact(g), "compact");
    std::printf("%-26s %10.1f ms  (off the writer's path)\n", "compact_build", ms_since(start));
    // Any write installs the pending base. A property write adds no overlay
    // entity (unlike add_node), so what follows really is freshly compacted.
    start = Clock::now();
    must(graph_lite_set_int(g, GRAPH_LITE_NODE, 1, "installed", 1), "install");
    std::printf("%-26s %10.1f ms  (writer, under the lock)\n", "compact_install", ms_since(start));
    double debt = 1.0;
    must(graph_lite_compaction_debt(g, &debt), "debt");
    if (debt != 0.0) {
        std::fprintf(stderr, "algo_bench: install left debt %g\n", debt);
        return 1;
    }

    // The same reads on the freshly compacted state: no overlay, no
    // tombstones, so algorithms copy the base's forward CSR wholesale.
    graph_lite_graph* compacted = nullptr;
    must(graph_lite_snapshot(g, &compacted), "snapshot");
    start = Clock::now();
    must(graph_lite_traversal_open(compacted, 1, GRAPH_LITE_WALK_BREADTH_FIRST,
                                   GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, UINT64_MAX, UINT64_MAX,
                                   &walk),
         "bfs");
    row("bfs_traversal_compacted", ms_since(start), static_cast<double>(scanned), "edges");
    graph_lite_traversal_destroy(walk);
    ids.resize(graph_lite_node_count(compacted));
    scores.resize(ids.size());
    start = Clock::now();
    must(graph_lite_pagerank(compacted, nullptr, 0.85, 20, 0.0, nullptr, 0, ids.data(),
                             scores.data(), ids.size(), &written),
         "pagerank");
    std::printf("%-26s %10.1f ms\n", "pagerank_20_compacted", ms_since(start));
    graph_lite_graph_destroy(compacted);

    graph_lite_graph_destroy(snap);
    graph_lite_graph_destroy(g);
    return 0;
}
