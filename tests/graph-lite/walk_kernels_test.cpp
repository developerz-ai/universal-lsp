// The walk kernels: bidirectional shortest paths against a reference BFS,
// tag-set filters against the single-tag walks, both visited-set shapes,
// deep chains through every deep walk on a small stack, and
// bit-identical algorithm output across threads.
#include "graph-lite.h"

#include "algo_reference.hpp"
#include "model_test_support.h"

#include <gtest/gtest.h>
#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#endif

#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <thread>

namespace {

namespace ref = graph_lite_test;

struct FilterDeleter {
    void operator()(graph_lite_filter* f) const { graph_lite_filter_destroy(f); }
};

using FilterPtr = std::unique_ptr<graph_lite_filter, FilterDeleter>;

FilterPtr make_filter(const std::set<graph_lite_tag>& nodes,
                      const std::set<graph_lite_tag>& edges) {
    graph_lite_filter* raw = nullptr;
    EXPECT_EQ(graph_lite_filter_create(&raw), GRAPH_LITE_OK);
    for (const graph_lite_tag t : nodes)
        EXPECT_EQ(graph_lite_filter_add_node_tag(raw, t), GRAPH_LITE_OK);
    for (const graph_lite_tag t : edges)
        EXPECT_EQ(graph_lite_filter_add_edge_tag(raw, t), GRAPH_LITE_OK);
    return FilterPtr(raw);
}

GraphPtr random_graph(uint64_t seed, int n, int m) {
    std::mt19937_64 rng(seed);
    GraphPtr g = make_graph();
    Ids nodes;
    for (int i = 0; i < n; ++i)
        nodes.push_back(add_node(g.get(), rng() % 3));
    for (int i = 0; i < m; ++i)
        (void)add_edge(g.get(), nodes[rng() % nodes.size()], nodes[rng() % nodes.size()],
                       rng() % 2);
    return g;
}

Ids walk(graph_lite_traversal* t) {
    Ids ids;
    graph_lite_id id = 0;
    while (graph_lite_traversal_next(t, &id) == GRAPH_LITE_OK)
        ids.push_back(id);
    graph_lite_traversal_destroy(t);
    return ids;
}

// Builds a chain 1 -> 2 -> ... -> n in one bulk batch; `cycle` closes it.
GraphPtr chain(uint64_t n, bool cycle) {
    GraphPtr g = make_graph();
    graph_lite_id nodes = 0, edges = 0;
    EXPECT_EQ(graph_lite_reserve_node_ids(g.get(), n, &nodes), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_reserve_edge_ids(g.get(), n, &edges), GRAPH_LITE_OK);
    graph_lite_batch* b = nullptr;
    EXPECT_EQ(graph_lite_batch_create(&b), GRAPH_LITE_OK);
    for (uint64_t i = 0; i < n; ++i)
        (void)graph_lite_batch_add_node(b, nodes + i, 1);
    for (uint64_t i = 0; i + 1 < n; ++i)
        (void)graph_lite_batch_add_edge(b, edges + i, nodes + i, nodes + i + 1, 1);
    if (cycle)
        (void)graph_lite_batch_add_edge(b, edges + n - 1, nodes + n - 1, nodes, 1);
    EXPECT_EQ(graph_lite_batch_apply(g.get(), b, nullptr), GRAPH_LITE_OK);
    graph_lite_batch_destroy(b);
    return g;
}

// Every returned path is admissible and as short as a plain BFS says.
TEST(GraphLiteKernels, ShortestPathsMatchReferenceDistances) {
    for (const uint64_t seed : {51u, 52u}) {
        GraphPtr g = random_graph(seed, 400, 700);
        for (const auto& [nodes, edges] :
             std::vector<std::pair<std::set<graph_lite_tag>, std::set<graph_lite_tag>>>{
                 {{}, {}}, {{0, 1}, {1}}}) {
            const FilterPtr f = make_filter(nodes, edges);
            const ref::Model all(g.get());
            const ref::Model model(g.get(), {}, edges); // edge filter only; nodes checked below
            std::map<graph_lite_id, graph_lite_tag> tag;
            for (const graph_lite_id id : all.ids)
                (void)graph_lite_node_tag(g.get(), id, &tag[id]);
            const auto admitted = [&](graph_lite_id id) {
                return nodes.empty() || nodes.count(tag[id]);
            };
            for (const bool reverse : {false, true})
                for (size_t s = 0; s < 400; s += 37)
                    for (size_t t = 0; t < 400; t += 41) {
                        // Reference distance: BFS through admitted nodes.
                        std::vector<uint64_t> dist(model.size(), UINT64_MAX);
                        std::vector<size_t> frontier{s};
                        dist[s] = 0;
                        for (uint64_t d = 0; !frontier.empty(); ++d) {
                            std::vector<size_t> next;
                            for (const size_t u : frontier)
                                for (const size_t w : reverse ? model.in[u] : model.out[u])
                                    if (dist[w] == UINT64_MAX && admitted(model.ids[w])) {
                                        dist[w] = d + 1;
                                        next.push_back(w);
                                    }
                            frontier = next;
                        }
                        Ids path(500);
                        uint64_t count = 0;
                        const graph_lite_status st = graph_lite_shortest_path_filtered(
                            g.get(), model.ids[s], model.ids[t],
                            reverse ? GRAPH_LITE_WALK_REVERSE : GRAPH_LITE_WALK_FORWARD, f.get(),
                            path.data(), path.size(), &count);
                        if (dist[t] == UINT64_MAX) {
                            EXPECT_EQ(st, GRAPH_LITE_ERR_NO_PATH);
                            continue;
                        }
                        ASSERT_EQ(st, GRAPH_LITE_OK);
                        ASSERT_EQ(count, dist[t] + 1) << "seed " << seed << " " << s << "->" << t;
                        EXPECT_EQ(path[0], model.ids[s]);
                        EXPECT_EQ(path[count - 1], model.ids[t]);
                        for (uint64_t i = 1; i < count; ++i) {
                            const size_t u = model.index.at(path[i - 1]);
                            const size_t w = model.index.at(path[i]);
                            const auto& adj = reverse ? model.in[u] : model.out[u];
                            EXPECT_NE(std::find(adj.begin(), adj.end(), w), adj.end());
                            EXPECT_TRUE(admitted(path[i]));
                        }
                    }
        }
    }
}

// A one-tag filter handle walks exactly like the single-tag arguments, and a
// two-tag set reaches the union.
TEST(GraphLiteKernels, FilterHandlesMatchSingleTagWalks) {
    GraphPtr g = random_graph(61, 3000, 6000);
    const FilterPtr one = make_filter({1}, {0});
    for (const auto order : {GRAPH_LITE_WALK_BREADTH_FIRST, GRAPH_LITE_WALK_DEPTH_FIRST}) {
        graph_lite_traversal* a = nullptr;
        graph_lite_traversal* b = nullptr;
        ASSERT_EQ(graph_lite_traversal_open(g.get(), 5, order, GRAPH_LITE_WALK_FORWARD, 1, 1, 1, 0,
                                            UINT64_MAX, UINT64_MAX, &a),
                  GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_traversal_open_filtered(g.get(), 5, order, GRAPH_LITE_WALK_FORWARD,
                                                     one.get(), UINT64_MAX, UINT64_MAX, &b),
                  GRAPH_LITE_OK);
        EXPECT_EQ(walk(a), walk(b));
    }
    const FilterPtr two = make_filter({0, 2}, {});
    graph_lite_traversal* t = nullptr;
    ASSERT_EQ(graph_lite_traversal_open_filtered(g.get(), 5, GRAPH_LITE_WALK_BREADTH_FIRST,
                                                 GRAPH_LITE_WALK_FORWARD, two.get(), UINT64_MAX,
                                                 UINT64_MAX, &t),
              GRAPH_LITE_OK);
    const Ids got = walk(t);
    for (size_t i = 1; i < got.size(); ++i) {
        graph_lite_tag tag = 9;
        (void)graph_lite_node_tag(g.get(), got[i], &tag);
        EXPECT_NE(tag, 1u);
    }
    // A set whose tags no entity carries admits nothing past the start.
    const FilterPtr none = make_filter({77}, {});
    ASSERT_EQ(graph_lite_traversal_open_filtered(g.get(), 5, GRAPH_LITE_WALK_BREADTH_FIRST,
                                                 GRAPH_LITE_WALK_FORWARD, none.get(), UINT64_MAX,
                                                 UINT64_MAX, &t),
              GRAPH_LITE_OK);
    EXPECT_EQ(walk(t), Ids{5});
    EXPECT_EQ(graph_lite_filter_add_node_tag(nullptr, 1), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_filter_create(nullptr), GRAPH_LITE_ERR_INVALID_ARGUMENT);
}

struct Walked {
    Ids ids;
    bool partial = false;

    bool operator==(const Walked&) const = default;
};

// The textbook breadth-first walk over the public edge listings: adjacency is
// ascending edge id, a node joins at discovery, and the walk is partial when a
// limit kept out a node nothing else let in.
Walked reference_walk(const graph_lite_graph* g, graph_lite_id start, bool reverse,
                      const std::set<graph_lite_tag>& nodes, const std::set<graph_lite_tag>& edges,
                      uint64_t max_depth, uint64_t max_results) {
    std::vector<std::pair<graph_lite_id, uint64_t>> queue{{start, 0}};
    std::set<graph_lite_id> seen{start};
    std::set<graph_lite_id> refused;
    for (size_t head = 0; head < queue.size(); ++head) {
        const auto [id, depth] = queue[head];
        for (const graph_lite_id e : reverse ? in_of(g, id) : out_of(g, id)) {
            graph_lite_id from = 0, to = 0;
            graph_lite_tag edge_tag = 0, node_tag = 0;
            EXPECT_EQ(graph_lite_edge_info(g, e, &from, &to, &edge_tag), GRAPH_LITE_OK);
            const graph_lite_id next = reverse ? from : to;
            EXPECT_EQ(graph_lite_node_tag(g, next, &node_tag), GRAPH_LITE_OK);
            if ((!edges.empty() && !edges.count(edge_tag)) ||
                (!nodes.empty() && !nodes.count(node_tag)) || seen.count(next))
                continue;
            if (depth >= max_depth || queue.size() >= max_results) {
                refused.insert(next);
                continue;
            }
            seen.insert(next);
            queue.emplace_back(next, depth + 1);
        }
    }
    Walked out;
    for (const auto& [id, depth] : queue)
        out.ids.push_back(id);
    for (const graph_lite_id id : refused)
        out.partial = out.partial || !seen.count(id);
    return out;
}

// Order and the partial flag, node for node, in every combination of storage
// state (a base under an overlay, a compacted base of consecutive ids, one whose
// ids have gaps), direction, filter and limit. 6000 slots: large enough that the walk
// leaves its small visited set.
TEST(GraphLiteKernels, BreadthFirstWalkMatchesReference) {
    GraphPtr overlay = random_graph(91, 6000, 14000); // a base, then an overlay
    for (graph_lite_id id = 50; id < 6000; id += 13)
        ASSERT_EQ(graph_lite_remove_node(overlay.get(), id), GRAPH_LITE_OK);
    GraphPtr compacted = random_graph(92, 6000, 14000);
    ASSERT_EQ(graph_lite_compact(compacted.get()), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_set_int(compacted.get(), GRAPH_LITE_NODE, 1, "installed", 1),
              GRAPH_LITE_OK);
    // A compacted base whose ids have gaps: no node is named by its position.
    GraphPtr gapped = random_graph(93, 6000, 14000);
    for (graph_lite_id id = 50; id < 6000; id += 13)
        ASSERT_EQ(graph_lite_remove_node(gapped.get(), id), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_compact(gapped.get()), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_set_int(gapped.get(), GRAPH_LITE_NODE, 1, "installed", 1), GRAPH_LITE_OK);

    struct Limits {
        uint64_t depth, results;
    };

    for (const graph_lite_graph* g : {overlay.get(), compacted.get(), gapped.get()})
        for (const bool reverse : {false, true})
            for (const auto& [nodes, edges] :
                 std::vector<std::pair<std::set<graph_lite_tag>, std::set<graph_lite_tag>>>{
                     {{}, {}}, {{}, {1}}, {{0, 2}, {}}})
                for (const Limits limits :
                     {Limits{UINT64_MAX, UINT64_MAX}, Limits{4, UINT64_MAX}, Limits{0, UINT64_MAX},
                      Limits{UINT64_MAX, 700}, Limits{6, 700}, Limits{UINT64_MAX, 1}}) {
                    const FilterPtr f = make_filter(nodes, edges);
                    graph_lite_traversal* t = nullptr;
                    ASSERT_EQ(graph_lite_traversal_open_filtered(
                                  g, 5, GRAPH_LITE_WALK_BREADTH_FIRST,
                                  reverse ? GRAPH_LITE_WALK_REVERSE : GRAPH_LITE_WALK_FORWARD,
                                  f.get(), limits.depth, limits.results, &t),
                              GRAPH_LITE_OK);
                    Walked got;
                    int partial = 0;
                    ASSERT_EQ(graph_lite_traversal_partial(t, &partial), GRAPH_LITE_OK);
                    got.partial = partial != 0;
                    got.ids = walk(t);
                    const Walked want =
                        reference_walk(g, 5, reverse, nodes, edges, limits.depth, limits.results);
                    EXPECT_TRUE(got == want) << (g == overlay.get()  ? "overlay"
                                                 : g == gapped.get() ? "gapped"
                                                                     : "compacted")
                                             << " reverse " << reverse << " depth " << limits.depth
                                             << " results " << limits.results;
                }
}

// One node whose list is longer than the walk writes in one go, most of it
// parallel edges to nodes already met: the unfiltered step keeps each node once,
// in list order, across the parts it takes the list in.
TEST(GraphLiteKernels, LongListOfParallelEdgesIsWalkedInOrder) {
    constexpr uint64_t kNodes = 7000; // past 4096 slots: the walk leaves its small set
    constexpr uint64_t kFan = 300;    // met before the hub: the set is a bitmap by then
    constexpr uint64_t kHubEdges = 10000;
    GraphPtr g = make_graph();
    graph_lite_id nodes = 0, edges = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), kNodes, &nodes), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), 2 * kFan + kHubEdges, &edges), GRAPH_LITE_OK);
    graph_lite_batch* b = nullptr;
    ASSERT_EQ(graph_lite_batch_create(&b), GRAPH_LITE_OK);
    for (uint64_t i = 0; i < kNodes; ++i)
        ASSERT_EQ(graph_lite_batch_add_node(b, nodes + i, 1), GRAPH_LITE_OK);
    const graph_lite_id origin = nodes, hub = nodes + 1;
    graph_lite_id next_edge = edges;
    for (uint64_t i = 0; i < kFan; ++i) {
        ASSERT_EQ(graph_lite_batch_add_edge(b, next_edge++, origin, nodes + 2 + i, 1),
                  GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_batch_add_edge(b, next_edge++, nodes + 2 + i, hub, 1), GRAPH_LITE_OK);
    }
    for (uint64_t i = 0; i < kHubEdges; ++i) // every third edge reaches a node not met yet
        ASSERT_EQ(graph_lite_batch_add_edge(b, next_edge++, hub,
                                            nodes + (i % 3 == 0 ? 2 + kFan + i / 3 : 2 + i % 7), 1),
                  GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_apply(g.get(), b, nullptr), GRAPH_LITE_OK);
    graph_lite_batch_destroy(b);
    graph_lite_traversal* t = nullptr;
    ASSERT_EQ(graph_lite_traversal_open(g.get(), origin, GRAPH_LITE_WALK_BREADTH_FIRST,
                                        GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, UINT64_MAX, UINT64_MAX,
                                        &t),
              GRAPH_LITE_OK);
    const Ids got = walk(t);
    const Walked want = reference_walk(g.get(), origin, false, {}, {}, UINT64_MAX, UINT64_MAX);
    EXPECT_EQ(got, want.ids);
    EXPECT_EQ(got.size(), 2 + kFan + (kHubEdges + 2) / 3);
}

// A result-limited walk on a large graph takes the small visited set; its
// output is the prefix of the unlimited walk's.
TEST(GraphLiteKernels, SmallVisitedSetAgreesWithPagedSet) {
    GraphPtr g = random_graph(71, 20000, 60000);
    graph_lite_traversal* full = nullptr;
    graph_lite_traversal* limited = nullptr;
    ASSERT_EQ(graph_lite_traversal_open(g.get(), 1, GRAPH_LITE_WALK_BREADTH_FIRST,
                                        GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, UINT64_MAX, UINT64_MAX,
                                        &full),
              GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_traversal_open(g.get(), 1, GRAPH_LITE_WALK_BREADTH_FIRST,
                                        GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, UINT64_MAX, 20,
                                        &limited),
              GRAPH_LITE_OK);
    const Ids all = walk(full);
    const Ids some = walk(limited);
    ASSERT_EQ(some.size(), 20u);
    EXPECT_TRUE(std::equal(some.begin(), some.end(), all.begin()));
}

/// Runs `body` on a thread whose whole stack is `bytes`: a walk that recursed
/// per node would overflow it at a depth far below the graph's.
void on_small_stack(unsigned bytes, const std::function<void()>& body) {
#ifdef _WIN32
    const auto run = [](void* f) -> unsigned {
        (*static_cast<const std::function<void()>*>(f))();
        return 0;
    };
    const auto thread = reinterpret_cast<HANDLE>(
        _beginthreadex(nullptr, bytes, run, const_cast<std::function<void()>*>(&body),
                       STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
    ASSERT_NE(thread, nullptr);
    const DWORD status = WaitForSingleObject(thread, INFINITE);
    EXPECT_NE(CloseHandle(thread), FALSE);
    ASSERT_EQ(status, WAIT_OBJECT_0);
#else
    pthread_attr_t attr;
    ASSERT_EQ(pthread_attr_init(&attr), 0);
    ASSERT_EQ(pthread_attr_setstacksize(&attr, bytes), 0);
    pthread_t thread;
    const auto run = [](void* f) -> void* {
        (*static_cast<const std::function<void()>*>(f))();
        return nullptr;
    };
    ASSERT_EQ(
        pthread_create(&thread, &attr, run, const_cast<void*>(static_cast<const void*>(&body))), 0);
    ASSERT_EQ(pthread_join(thread, nullptr), 0);
    pthread_attr_destroy(&attr);
#endif
}

// A deep chain and cycle through SCC, DFS, reach and paths: every deep walk
// keeps its stack on the heap. Depth is what matters, not node count, so the
// walks run on a 512 KiB stack: per-node recursion over 100 000 nodes needs
// >= 1.6 MB even at a 16-byte frame and faults here. (It ran a million nodes
// on the default 8 MiB stack before: 19 s of the suite proving the same.)
TEST(GraphLiteKernels, DeepChainNeedsNoStack) {
    on_small_stack(512U << 10, [] {
        constexpr uint64_t kN = 100000;
        GraphPtr line = chain(kN, false);
        uint64_t count = 0, groups = 0;
        Ids ids(kN), labels(kN);
        ASSERT_EQ(
            graph_lite_scc(line.get(), nullptr, ids.data(), labels.data(), kN, &count, &groups),
            GRAPH_LITE_OK);
        EXPECT_EQ(groups, kN);
        graph_lite_traversal* t = nullptr;
        ASSERT_EQ(graph_lite_traversal_open(line.get(), 1, GRAPH_LITE_WALK_DEPTH_FIRST,
                                            GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0, UINT64_MAX,
                                            UINT64_MAX, &t),
                  GRAPH_LITE_OK);
        EXPECT_EQ(walk(t).size(), kN);
        const graph_lite_id start = 1;
        uint64_t reach = 0;
        ASSERT_EQ(graph_lite_k_hop_count(line.get(), nullptr, GRAPH_LITE_WALK_FORWARD, &start, 1,
                                         UINT32_MAX, &reach),
                  GRAPH_LITE_OK);
        EXPECT_EQ(reach, kN - 1);
        ASSERT_EQ(graph_lite_shortest_path(line.get(), 1, kN, GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0,
                                           nullptr, 0, &count),
                  GRAPH_LITE_ERR_BUFFER_TOO_SMALL);
        EXPECT_EQ(count, kN);

        GraphPtr ring = chain(kN, true);
        ASSERT_EQ(
            graph_lite_scc(ring.get(), nullptr, ids.data(), labels.data(), kN, &count, &groups),
            GRAPH_LITE_OK);
        EXPECT_EQ(groups, 1u);
        EXPECT_EQ(labels[kN - 1], 1u);
    });
}

// Two long chains joined by many bridge nodes: the searches meet at every
// bridge at once. Each meet is scored from the depth recorded at discovery;
// retracing the parent chain per meet made this shape quadratic.
TEST(GraphLiteKernels, ManyMeetsAtDepthScoreInConstantTime) {
    constexpr int kLength = 10000;
    constexpr int kBridges = 10000;
    GraphPtr g = make_graph();
    const auto line = [&](graph_lite_id from) {
        for (int i = 0; i < kLength; ++i) {
            const graph_lite_id next = add_node(g.get());
            (void)add_edge(g.get(), from, next);
            from = next;
        }
        return from;
    };
    const graph_lite_id start = add_node(g.get());
    const graph_lite_id left = line(start);
    const graph_lite_id target = add_node(g.get());
    graph_lite_id right = add_node(g.get());
    const graph_lite_id right_end = right;
    for (int i = 0; i < kLength; ++i) { // right_end ... -> target, built backward
        const graph_lite_id prev = add_node(g.get());
        (void)add_edge(g.get(), prev, right);
        right = prev;
    }
    (void)add_edge(g.get(), right_end, target);
    for (int i = 0; i < kBridges; ++i) {
        const graph_lite_id bridge = add_node(g.get());
        (void)add_edge(g.get(), left, bridge);
        (void)add_edge(g.get(), bridge, right);
    }
    uint64_t count = 0;
    ASSERT_EQ(graph_lite_shortest_path(g.get(), start, target, GRAPH_LITE_WALK_FORWARD, 0, 0, 0, 0,
                                       nullptr, 0, &count),
              GRAPH_LITE_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(count, uint64_t{2} * kLength + 4); // both chains, a bridge, the target
}

// Same snapshot, four threads at once: bit-identical scores and labels.
TEST(GraphLiteKernels, AlgorithmsAreDeterministicAcrossThreads) {
    GraphPtr g = random_graph(81, 5000, 20000);
    graph_lite_graph* snap = nullptr;
    ASSERT_EQ(graph_lite_snapshot(g.get(), &snap), GRAPH_LITE_OK);
    const uint64_t n = graph_lite_node_count(snap);

    struct Run {
        std::vector<float> scores;
        Ids communities;
    };

    const auto compute = [&] {
        Run run;
        run.scores.resize(n);
        run.communities.resize(n);
        Ids ids(n);
        uint64_t count = 0;
        EXPECT_EQ(graph_lite_pagerank(snap, nullptr, 0.85, 20, 0, nullptr, 0, ids.data(),
                                      run.scores.data(), n, &count),
                  GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_label_propagation(snap, nullptr, 10, ids.data(),
                                               run.communities.data(), n, &count, nullptr),
                  GRAPH_LITE_OK);
        return run;
    };
    const Run want = compute();
    std::vector<Run> runs(4);
    std::vector<std::thread> threads;
    for (Run& run : runs)
        threads.emplace_back([&run, &compute] { run = compute(); });
    for (std::thread& thread : threads)
        thread.join();
    for (const Run& run : runs) {
        EXPECT_EQ(std::memcmp(run.scores.data(), want.scores.data(), n * sizeof(float)), 0);
        EXPECT_EQ(run.communities, want.communities);
    }
    graph_lite_graph_destroy(snap);
}

} // namespace
