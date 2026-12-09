// Deterministic benchmark of the public C API — the numbers behind
// docs/graph-lite/benchmark.md. Fixed seed, fixed iteration counts, wall-clock
// timings only: this prints measurements, it asserts nothing about them, so a
// slow box changes the numbers and never the exit status.
//
// Build and run (release preset, RelWithDebInfo):
//   cmake --preset release && cmake --build --preset release --target graph_lite_bench
//   ./build/release/graph-lite/graph_lite_bench
//
// Calls the C functions directly, in the shape an FFI binding would: degree
// query, then a caller-owned buffer copy. No timing assertions anywhere.
#include "graph-lite.h"

#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

namespace {

constexpr uint64_t kNodes = 100000;
constexpr uint64_t kEdges = 500000;
constexpr uint64_t kWalkRepeats = 3;
constexpr uint64_t kSeed = 12345;
// The storage budget the footprint rows are held to (docs/graph-lite/README.md):
// bytes per node and per edge, both directions materialized, no properties.
constexpr uint64_t kBudgetNodeBytes = 32;
constexpr uint64_t kBudgetEdgeBytes = 48;

using Clock = std::chrono::steady_clock;

// Accumulated and printed so the walk loops cannot be optimized away as dead
// work; the value itself carries no meaning.
uint64_t g_sink = 0;

struct Row {
    const char* name;
    uint64_t ops;
    double ms;
    double ns_per_op;
    double bytes_per_node;
    double bytes_per_edge;
    double budget_used; // bytes / (32 * nodes + 48 * edges), or -1 for timing rows
};

double elapsed_ms(Clock::time_point start) {
    const auto span = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
    return static_cast<double>(span.count()) / 1e6;
}

void must_ok(graph_lite_status status, const char* what) {
    if (status != GRAPH_LITE_OK) {
        std::printf("bench aborted: %s returned %s\n", what, graph_lite_status_string(status));
        std::abort();
    }
}

Row make_row(const char* name, uint64_t ops, double ms, uint64_t bytes, uint64_t nodes,
             uint64_t edges) {
    Row row;
    row.name = name;
    row.ops = ops;
    row.ms = ms;
    row.ns_per_op = ops > 0 ? ms * 1e6 / static_cast<double>(ops) : -1.0;
    row.bytes_per_node = nodes > 0 ? static_cast<double>(bytes) / static_cast<double>(nodes) : -1.0;
    row.bytes_per_edge = edges > 0 ? static_cast<double>(bytes) / static_cast<double>(edges) : -1.0;
    const uint64_t budget = kBudgetNodeBytes * nodes + kBudgetEdgeBytes * edges;
    row.budget_used = budget > 0 ? static_cast<double>(bytes) / static_cast<double>(budget) : -1.0;
    return row;
}

void print_row(const Row& row) {
    std::printf("%-14s %11" PRIu64 " ", row.name, row.ops);
    if (row.ops > 0)
        std::printf("%10.1f %12.0f ", row.ms, row.ns_per_op);
    else
        std::printf("%10s %12s ", "--", "--");
    if (row.bytes_per_node >= 0.0)
        std::printf("%12.1f %12.1f %8.0f%%\n", row.bytes_per_node, row.bytes_per_edge,
                    row.budget_used * 100.0);
    else
        std::printf("%12s %12s %9s\n", "--", "--", "--");
}

graph_lite_id pick(const std::vector<graph_lite_id>& live, std::mt19937_64& rng) {
    return live[static_cast<size_t>(rng() % live.size())];
}

} // namespace

int main() {
    std::mt19937_64 rng(kSeed);
    std::vector<Row> rows;
    rows.reserve(6);

    graph_lite_graph* g = nullptr;
    if (graph_lite_graph_create(&g) != GRAPH_LITE_OK || g == nullptr) {
        std::printf("bench aborted: create returned OOM\n");
        return 1;
    }
    std::vector<graph_lite_id> live;
    live.reserve(static_cast<size_t>(kNodes));

    // -- bulk insert: the cold-start cost every embedder pays first ----------
    double ms = 0.0;
    {
        const auto t0 = Clock::now();
        for (uint64_t i = 0; i < kNodes; ++i) {
            graph_lite_id id = 0;
            must_ok(graph_lite_add_node(g, rng() % 16, &id), "add_node");
            live.push_back(id);
        }
        for (uint64_t e = 0; e < kEdges; ++e) {
            graph_lite_id id = 0;
            must_ok(graph_lite_add_edge(g, pick(live, rng), pick(live, rng), rng() % 16, &id),
                    "add_edge");
        }
        ms = elapsed_ms(t0);
        uint64_t bytes = 0;
        must_ok(graph_lite_graph_memory_usage(g, &bytes), "memory_usage");
        rows.push_back(make_row("bulk_insert", kNodes + kEdges, ms, bytes, kNodes, kEdges));
        g_sink += bytes;
    }

    // -- full forward walk: degree + neighbor copy for every node ------------
    {
        std::vector<graph_lite_id> buf;
        const auto t0 = Clock::now();
        for (uint64_t rep = 0; rep < kWalkRepeats; ++rep) {
            for (const graph_lite_id id : live) {
                uint64_t deg = 0;
                must_ok(graph_lite_node_out_degree(g, id, &deg), "out_degree");
                if (deg > buf.size())
                    buf.resize(static_cast<size_t>(deg));
                if (deg > 0) {
                    uint64_t count = 0;
                    must_ok(graph_lite_node_out_neighbors(g, id, buf.data(), deg, &count),
                            "out_neighbors");
                    for (uint64_t i = 0; i < count; ++i)
                        g_sink += buf[i];
                }
            }
        }
        rows.push_back(make_row("forward_walk", kNodes * kWalkRepeats, elapsed_ms(t0), 0, 0, 0));
    }

    // -- full reverse walk: the direction that must not be second-class ------
    {
        std::vector<graph_lite_id> buf;
        const auto t0 = Clock::now();
        for (uint64_t rep = 0; rep < kWalkRepeats; ++rep) {
            for (const graph_lite_id id : live) {
                uint64_t deg = 0;
                must_ok(graph_lite_node_in_degree(g, id, &deg), "in_degree");
                if (deg > buf.size())
                    buf.resize(static_cast<size_t>(deg));
                if (deg > 0) {
                    uint64_t count = 0;
                    must_ok(graph_lite_node_in_neighbors(g, id, buf.data(), deg, &count),
                            "in_neighbors");
                    for (uint64_t i = 0; i < count; ++i)
                        g_sink += buf[i];
                }
            }
        }
        rows.push_back(make_row("reverse_walk", kNodes * kWalkRepeats, elapsed_ms(t0), 0, 0, 0));
    }

    // -- remove/re-add churn: half the nodes cascade away, then come back ----
    {
        const auto t0 = Clock::now();
        uint64_t ops = 0;
        // Descending indices: a swap-remove never disturbs an index below the
        // cursor, so every second entry goes without reshuffling the rest.
        for (size_t i = live.size(); i >= 2; i -= 2) {
            const graph_lite_id id = live[i - 2];
            must_ok(graph_lite_remove_node(g, id), "remove_node");
            live[i - 2] = live.back();
            live.pop_back();
            ++ops;
        }
        for (uint64_t i = 0; i < kNodes / 2; ++i) {
            graph_lite_id id = 0;
            must_ok(graph_lite_add_node(g, rng() % 16, &id), "add_node");
            live.push_back(id);
            ++ops;
        }
        for (uint64_t e = 0; e < kEdges / 2; ++e) {
            graph_lite_id id = 0;
            must_ok(graph_lite_add_edge(g, pick(live, rng), pick(live, rng), rng() % 16, &id),
                    "add_edge");
            ++ops;
        }
        rows.push_back(make_row("churn", ops, elapsed_ms(t0), 0, 0, 0));
    }

    // -- storage footprint after the churn (fragmentation included) ----------
    {
        uint64_t bytes = 0;
        uint64_t nodes = 0;
        uint64_t edges = 0;
        must_ok(graph_lite_graph_memory_usage(g, &bytes), "memory_usage");
        nodes = graph_lite_node_count(g);
        edges = graph_lite_edge_count(g);
        rows.push_back(make_row("footprint", 0, 0.0, bytes, nodes, edges));
        g_sink += bytes;
    }

    // -- bulk insert through one batch: the same graph as bulk_insert (same
    // seed, same draws), recorded and applied in one call — the path a cold
    // start should take. Its own graph, so the rows above are unchanged.
    {
        std::mt19937_64 same(kSeed);
        graph_lite_graph* bulk = nullptr;
        must_ok(graph_lite_graph_create(&bulk), "create");
        const auto t0 = Clock::now();
        graph_lite_id first_node = 0;
        graph_lite_id first_edge = 0;
        must_ok(graph_lite_reserve_node_ids(bulk, kNodes, &first_node), "reserve_node_ids");
        must_ok(graph_lite_reserve_edge_ids(bulk, kEdges, &first_edge), "reserve_edge_ids");
        graph_lite_batch* batch = nullptr;
        must_ok(graph_lite_batch_create(&batch), "batch_create");
        for (uint64_t i = 0; i < kNodes; ++i)
            must_ok(graph_lite_batch_add_node(batch, first_node + i, same() % 16),
                    "batch_add_node");
        for (uint64_t e = 0; e < kEdges; ++e) {
            const graph_lite_id from = first_node + same() % kNodes;
            const graph_lite_id to = first_node + same() % kNodes;
            must_ok(graph_lite_batch_add_edge(batch, first_edge + e, from, to, same() % 16),
                    "batch_add_edge");
        }
        must_ok(graph_lite_batch_apply(bulk, batch, nullptr), "batch_apply");
        const double batch_ms = elapsed_ms(t0);
        graph_lite_batch_destroy(batch);
        uint64_t bytes = 0;
        must_ok(graph_lite_graph_memory_usage(bulk, &bytes), "memory_usage");
        rows.push_back(make_row("bulk_batch", kNodes + kEdges, batch_ms, bytes, kNodes, kEdges));
        g_sink += bytes + graph_lite_edge_count(bulk);
        graph_lite_graph_destroy(bulk);
    }

    std::printf("graph-lite store benchmark (seed %" PRIu64 ", %" PRIu64 " walk repeats)\n", kSeed,
                kWalkRepeats);
    std::printf("%-14s %11s %10s %12s %12s %12s %9s\n", "scenario", "ops", "ms", "ns/op",
                "bytes/node", "bytes/edge", "budget");
    for (const Row& row : rows)
        print_row(row);
    std::printf("checksum %" PRIu64 " (guard against dead-code elimination)\n", g_sink);

    graph_lite_graph_destroy(g);
    return 0;
}
