// The thread contract, exercised: readers walk snapshots while a writer
// applies batches and single writes, builder threads reserve ids and record
// batches off-graph, and a compactor thread compacts — all at once. Every
// reader asserts its snapshot answers identically at the start and the end of
// its life. Meant for ThreadSanitizer (a -DULSP_SANITIZE=thread build); in
// other builds it still checks snapshot stability.
#include "graph-lite.h"

#include "model_test_support.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

struct Reading {
    size_t nodes = 0;
    size_t edges = 0;
    std::vector<graph_lite_id> walk;
    int64_t sum = 0;
    std::string texts;

    bool operator==(const Reading&) const = default;
};

// Counts, a breadth-first walk from node 1, a property sum and the string
// values: enough reads to touch base, overlay, tombstones, columns and the
// string bytes a snapshot shares with the graph.
Reading read(const graph_lite_graph* g) {
    Reading r;
    r.nodes = graph_lite_node_count(g);
    r.edges = graph_lite_edge_count(g);
    graph_lite_traversal* t = nullptr;
    if (graph_lite_traversal_open(g, 1, GRAPH_LITE_WALK_BREADTH_FIRST, GRAPH_LITE_WALK_FORWARD, 0,
                                  0, 0, 0, 3, 500, &t) == GRAPH_LITE_OK) {
        graph_lite_id id = 0;
        while (graph_lite_traversal_next(t, &id) == GRAPH_LITE_OK) {
            r.walk.push_back(id);
            int64_t v = 0;
            if (graph_lite_get_int(g, GRAPH_LITE_NODE, id, "w", &v) == GRAPH_LITE_OK)
                r.sum += v;
            char text[32] = {};
            size_t length = 0;
            if (graph_lite_get_string(g, GRAPH_LITE_NODE, id, "s", text, sizeof(text), &length) ==
                GRAPH_LITE_OK)
                r.texts += text;
        }
        graph_lite_traversal_destroy(t);
    }
    return r;
}

struct BatchQueue {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<graph_lite_batch*> batches;
    int open_builders = 0;
};

// Signs a builder off however it exits — a failed ASSERT returns early — so
// the writer never waits for a builder that is gone.
struct BuilderDone {
    BatchQueue& queue;

    explicit BuilderDone(BatchQueue& q) : queue(q) {}

    BuilderDone(const BuilderDone&) = delete;
    BuilderDone& operator=(const BuilderDone&) = delete;

    ~BuilderDone() {
        const std::lock_guard<std::mutex> lock(queue.mutex);
        --queue.open_builders;
        queue.ready.notify_one();
    }
};

TEST(GraphLiteConcurrency, SnapshotsStayStableUnderWriterBuildersAndCompactor) {
    GraphPtr g = make_graph();
    for (int i = 0; i < 2000; ++i) {
        const graph_lite_id id = add_node(g.get(), 1);
        ASSERT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, id, "w", i), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, id, "s",
                                        ("text " + std::to_string(i % 1500)).c_str()),
                  GRAPH_LITE_OK);
        if (i > 0)
            (void)add_edge(g.get(), id / 2, id);
    }
    constexpr int kBuilders = 2;
    constexpr int kBatchesPerBuilder = 40;
    std::atomic<bool> done{false};
    std::atomic<int> unstable{0};
    // Proof the race ran: a snapshot that lived across a write, and a
    // compaction. The writer keeps writing until both happened.
    std::atomic<uint64_t> writes{0};
    std::atomic<int> spanned{0};
    std::atomic<int> compactions{0};
    size_t removed = 0; // written by the writer only, read after join
    BatchQueue queue;
    queue.open_builders = kBuilders;

    std::vector<std::thread> threads;
    for (int b = 0; b < kBuilders; ++b)
        threads.emplace_back([&, b] { // reserve on any thread, record touching no graph
            const BuilderDone signed_off{queue};
            std::mt19937_64 rng(static_cast<uint64_t>(b) + 1);
            for (int i = 0; i < kBatchesPerBuilder; ++i) {
                graph_lite_id nodes = 0, edges = 0;
                ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 20, &nodes), GRAPH_LITE_OK);
                ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), 20, &edges), GRAPH_LITE_OK);
                graph_lite_batch* batch = nullptr;
                ASSERT_EQ(graph_lite_batch_create(&batch), GRAPH_LITE_OK);
                for (graph_lite_id k = 0; k < 20; ++k) {
                    (void)graph_lite_batch_add_node(batch, nodes + k, 2);
                    (void)graph_lite_batch_add_edge(batch, edges + k, 1 + rng() % 1000, nodes + k,
                                                    1);
                    (void)graph_lite_batch_set_int(batch, GRAPH_LITE_NODE, nodes + k, "w", 1);
                }
                const std::lock_guard<std::mutex> lock(queue.mutex);
                queue.batches.push_back(batch);
                queue.ready.notify_one();
            }
        });
    threads.emplace_back([&] { // the one writer
        std::mt19937_64 rng(7);
        for (;;) {
            graph_lite_batch* batch = nullptr;
            {
                std::unique_lock<std::mutex> lock(queue.mutex);
                queue.ready.wait(
                    lock, [&] { return !queue.batches.empty() || queue.open_builders == 0; });
                if (queue.batches.empty())
                    break;
                batch = queue.batches.front();
                queue.batches.pop_front();
            }
            EXPECT_EQ(graph_lite_batch_apply(g.get(), batch, nullptr), GRAPH_LITE_OK);
            graph_lite_batch_destroy(batch);
            if (graph_lite_remove_node(g.get(), 1001 + rng() % 999) == GRAPH_LITE_OK)
                ++removed;
            (void)add_edge(g.get(), 1 + rng() % 1000, 1 + rng() % 1000);
            // Lets go of a value snapshots may be reading, on this thread or theirs.
            EXPECT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, 1 + rng() % 100, "s",
                                            std::to_string(writes).c_str()),
                      GRAPH_LITE_OK);
            ++writes;
        }
        const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while ((spanned == 0 || compactions == 0) && std::chrono::steady_clock::now() < give_up) {
            (void)add_edge(g.get(), 1 + rng() % 1000, 1 + rng() % 1000);
            ++writes;
            std::this_thread::yield();
        }
        done = true;
    });
    threads.emplace_back([&] { // the compactor
        while (!done) {
            EXPECT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
            ++compactions;
            double debt = 0;
            EXPECT_EQ(graph_lite_compaction_debt(g.get(), &debt), GRAPH_LITE_OK);
        }
    });
    for (int r = 0; r < 3; ++r)
        threads.emplace_back([&] { // readers
            while (!done) {
                graph_lite_graph* snap = nullptr;
                ASSERT_EQ(graph_lite_snapshot(g.get(), &snap), GRAPH_LITE_OK);
                const uint64_t taken = writes; // every later write postdates the snapshot
                const Reading first = read(snap);
                std::this_thread::yield();
                if (!(read(snap) == first))
                    ++unstable;
                if (writes > taken)
                    ++spanned;
                graph_lite_graph_destroy(snap);
            }
        });
    for (std::thread& t : threads)
        t.join();
    EXPECT_EQ(unstable.load(), 0);
    EXPECT_GT(spanned.load(), 0) << "no snapshot lived across a write";
    EXPECT_GT(compactions.load(), 0) << "the compactor never ran";
    EXPECT_EQ(graph_lite_node_count(g.get()),
              2000u + kBuilders * kBatchesPerBuilder * 20u - removed);
}

} // namespace
