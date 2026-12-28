// The hand-off between threads, driven step by step: compactions built off
// the writer's path and offered in an order threads can produce, the snapshot
// cache, and id reservations that must survive a snapshot or a save. Links the
// library's internals (coordination.hpp) to interleave what one thread cannot.
#include "graph-lite.h"

#include "coordination.hpp"
#include "graph_dump.hpp"
#include "model_test_support.h"
#include "op_sequence.hpp"
#include "persistence_temp_file.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

// One lock the system refuses, which std::mutex reports by throwing. Linux only,
// where this definition comes before the C library's; ThreadSanitizer needs
// that place for its own.
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define GRAPH_LITE_TEST_TSAN 1
#endif
#endif
#if defined(__linux__) && !defined(__SANITIZE_THREAD__) && !defined(GRAPH_LITE_TEST_TSAN)
#define GRAPH_LITE_TEST_REFUSES_LOCKS 1
#include <dlfcn.h>
#include <pthread.h>

#include <cerrno>

static pthread_mutex_t* refused_lock = nullptr;

extern "C" int pthread_mutex_lock(pthread_mutex_t* mutex) noexcept {
    using Function = int (*)(pthread_mutex_t*);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "pthread_mutex_lock"));
    return mutex == refused_lock ? EAGAIN : real(mutex);
}
#endif

namespace {

using graph_lite::internal::build_pending;
using graph_lite::internal::Coordination;
using graph_lite::internal::offer_pending;
using graph_lite::internal::PendingCompaction;
using graph_lite::internal::Store;
using graph_lite_test::Choices;
using graph_lite_test::dump;
using graph_lite_test::Mismatch;
using graph_lite_test::Once;
using graph_lite_test::OpSequence;

const std::vector<std::string> kKeys{"name"};

GraphPtr sample(int nodes) {
    GraphPtr g = make_graph();
    for (int i = 0; i < nodes; ++i) {
        const graph_lite_id id = add_node(g.get(), static_cast<graph_lite_tag>(i % 3));
        if (i > 0)
            (void)add_edge(g.get(), id - 1, id);
    }
    return g;
}

Coordination& coord(GraphPtr& g) {
    return *g->coordination;
}

// The writer's base changes under a build: its compaction has installed.
void replace_base(GraphPtr& g) {
    ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    (void)add_node(g.get(), 7); // the write installs it
    ASSERT_EQ(coord(g).pending, nullptr);
}

TEST(GraphLiteCoordination, BuildOnReplacedBaseIsNotQueued) {
    GraphPtr g = sample(200);
    auto stale = build_pending(*g); // paused here, as a slow compactor would be
    replace_base(g);
    EXPECT_FALSE(offer_pending(*g, std::move(stale)));
    EXPECT_EQ(coord(g).pending, nullptr);
}

TEST(GraphLiteCoordination, OlderBuildNeverReplacesNewerOne) {
    GraphPtr g = sample(200);
    auto older = build_pending(*g);
    (void)add_node(g.get(), 1); // same base, newer state
    auto newer = build_pending(*g);
    const graph_lite_graph* newer_source = newer->source.get();
    ASSERT_TRUE(offer_pending(*g, std::move(newer)));
    EXPECT_FALSE(offer_pending(*g, std::move(older)));
    ASSERT_NE(coord(g).pending, nullptr);
    EXPECT_EQ(coord(g).pending->source.get(), newer_source);
}

// The install's own check, for a stale build that is queued anyway (one
// offered before the base changed): the write runs, the build is dropped.
TEST(GraphLiteCoordination, StaleBuildReachingInstallIsDiscarded) {
    GraphPtr g = sample(200);
    GraphPtr reference = sample(200);
    auto stale = build_pending(*g);
    replace_base(g);
    (void)add_node(reference.get(), 7);
    coord(g).pending = std::move(stale);
    (void)add_node(g.get(), 8);
    (void)add_node(reference.get(), 8);
    EXPECT_EQ(coord(g).pending, nullptr);
    EXPECT_EQ(coord(g).dropped_compactions, 0U); // refused, not failed
    EXPECT_EQ(dump(g.get(), kKeys), dump(reference.get(), kKeys));
}

// A compaction in two halves, as a slow thread makes one: built at one step of a
// sequence and handed over at a later one. The next write installs it, and has to
// fold in all that was written between the two.
struct InHalves {
    struct Tally {
        uint64_t installs = 0;
        uint64_t dead_nodes = 0; // live when it was built, and gone when handed over
        uint64_t dead_edges = 0;
        uint64_t added = 0;
    };

    Tally* tally;
    std::unique_ptr<PendingCompaction> built{};

    graph_lite_status operator()(graph_lite_graph* g) {
        if (!built) {
            built = build_pending(*g);
            return GRAPH_LITE_OK;
        }
        const Store& then = built->source->store;
        const Store& now = g->store;
        Tally sum = *tally;
        if (then.shared_base() == now.shared_base()) { // slots are only comparable then
            ++sum.installs;
            for (uint32_t node = 0; node < then.node_slots(); ++node)
                sum.dead_nodes += then.node_live(node) && !now.node_live(node) ? 1U : 0U;
            for (uint32_t edge = 0; edge < then.edge_slots(); ++edge)
                sum.dead_edges += then.edge_live(edge) && !now.edge_live(edge) ? 1U : 0U;
            sum.added += uint64_t{now.node_slots() - then.node_slots()} +
                         (now.edge_slots() - then.edge_slots());
        }
        if (offer_pending(*g, std::exchange(built, nullptr)))
            *tally = sum;
        return GRAPH_LITE_OK;
    }
};

TEST(GraphLiteCoordination, WritesBetweenTheHalvesOfACompactionAreFoldedIn) {
    InHalves::Tally tally;
    for (uint64_t seed = 1; seed <= 16; ++seed) {
        SCOPED_TRACE("seed " + std::to_string(seed));
        std::mt19937_64 rng(seed);
        std::vector<uint8_t> bytes(3000);
        for (uint8_t& byte : bytes)
            byte = static_cast<uint8_t>(rng());
        try {
            OpSequence<Once, InHalves> sequence(Choices(bytes), 1, {}, {}, InHalves{&tally});
            sequence.run();
        } catch (const Mismatch& mismatch) {
            ADD_FAILURE() << mismatch.what();
        }
    }
    // Each kind of write did come between, or nothing was tested.
    EXPECT_GT(tally.installs, 0U);
    EXPECT_GT(tally.dead_nodes, 0U);
    EXPECT_GT(tally.dead_edges, 0U);
    EXPECT_GT(tally.added, 0U);
}

// The cache keeps the last snapshot for reuse until a write makes it stale;
// from then on it must not keep that copy alive for nobody.
TEST(GraphLiteCoordination, WriteReleasesStaleSnapshotCache) {
    GraphPtr g = sample(10);
    graph_lite_graph* snap = nullptr;
    ASSERT_EQ(graph_lite_snapshot(g.get(), &snap), GRAPH_LITE_OK);
    graph_lite_graph_destroy(snap);
    EXPECT_NE(coord(g).cached, nullptr);
    (void)add_node(g.get());
    EXPECT_EQ(coord(g).cached, nullptr);
}

// A reservation is a promise that the ids are never issued again — also
// after a snapshot of the graph, or the graph itself, is saved and reloaded.
TEST(GraphLiteCoordination, ReservationsOutliveSnapshotsAndSaves) {
    GraphPtr g = sample(10);
    graph_lite_graph* early = nullptr; // cached before the reservation
    ASSERT_EQ(graph_lite_snapshot(g.get(), &early), GRAPH_LITE_OK);
    graph_lite_graph_destroy(early);
    graph_lite_id first = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 5, &first), GRAPH_LITE_OK);
    graph_lite_graph* snap = nullptr;
    ASSERT_EQ(graph_lite_snapshot(g.get(), &snap), GRAPH_LITE_OK);
    const GraphPtr frozen(snap);
    for (const graph_lite_graph* source : {static_cast<const graph_lite_graph*>(g.get()),
                                           static_cast<const graph_lite_graph*>(frozen.get())}) {
        const TempFile file("reservations");
        ASSERT_EQ(graph_lite_save(source, file.path.c_str(), nullptr), GRAPH_LITE_OK);
        graph_lite_graph* raw = nullptr;
        ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
        const GraphPtr loaded(raw);
        EXPECT_GE(add_node(loaded.get()), first + 5);
    }
}

// A batch may take ids out of the middle of a reservation. What is left on
// either side of them can still be applied; the ids it took, and the ones past
// the end, cannot.
TEST(GraphLiteCoordination, BothSidesOfAReservationOutliveItsMiddle) {
    const GraphPtr g = make_graph();
    graph_lite_id n = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 5, &n), GRAPH_LITE_OK);
    const auto apply = [&g](const std::vector<graph_lite_id>& ids, uint64_t* op) {
        graph_lite_batch* batch = nullptr;
        EXPECT_EQ(graph_lite_batch_create(&batch), GRAPH_LITE_OK);
        for (const graph_lite_id id : ids)
            EXPECT_EQ(graph_lite_batch_add_node(batch, id, 1), GRAPH_LITE_OK);
        const graph_lite_status status = graph_lite_batch_apply(g.get(), batch, op);
        graph_lite_batch_destroy(batch);
        return status;
    };
    uint64_t op = 99;
    EXPECT_EQ(apply({n + 3, n + 4, n + 5}, &op), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(op, 2u);
    EXPECT_EQ(graph_lite_node_count(g.get()), 0u);
    EXPECT_EQ(apply({n + 1, n + 2}, nullptr), GRAPH_LITE_OK);
    op = 99;
    EXPECT_EQ(apply({n, n + 2}, &op), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(op, 1u);
    EXPECT_EQ(apply({n, n + 3, n + 4}, nullptr), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_node_count(g.get()), 5u);
}

// A handle at the reference limit refuses one more instead of wrapping the
// count (a wrapped count frees a handle still in use).
TEST(GraphLiteCoordination, SnapshotReferencesRefuseToWrap) {
    GraphPtr g = sample(10);
    graph_lite_graph* snap = nullptr;
    ASSERT_EQ(graph_lite_snapshot(g.get(), &snap), GRAPH_LITE_OK);
    const GraphPtr held(snap);
    const uint32_t refs = snap->refs.load();
    snap->refs.store(UINT32_MAX);
    graph_lite_graph* again = nullptr;
    EXPECT_EQ(graph_lite_snapshot(snap, &again), GRAPH_LITE_ERR_OUT_OF_MEMORY);    // read-only path
    EXPECT_EQ(graph_lite_snapshot(g.get(), &again), GRAPH_LITE_ERR_OUT_OF_MEMORY); // cached path
    EXPECT_EQ(again, nullptr);
    EXPECT_EQ(snap->refs.load(), UINT32_MAX);
    snap->refs.store(refs);
}

#ifdef GRAPH_LITE_TEST_REFUSES_LOCKS
// A lock that cannot be taken is a status like any other refusal: it must not
// unwind through, or terminate inside, a C caller.
TEST(GraphLiteCoordination, RefusedLockIsAStatus) {
    GraphPtr g = sample(10);
    const std::string before = dump(g.get(), kKeys);
    graph_lite_batch* batch = nullptr;
    ASSERT_EQ(graph_lite_batch_create(&batch), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_set_int(batch, GRAPH_LITE_NODE, 1, "name", 1), GRAPH_LITE_OK);
    graph_lite_id id = 0;
    graph_lite_graph* snap = nullptr;
    double debt = 0;
    refused_lock = coord(g).mutex.native_handle();
    const std::vector<graph_lite_status> refused{
        graph_lite_compaction_debt(g.get(), &debt),
        graph_lite_add_node(g.get(), 1, &id),
        graph_lite_add_edge(g.get(), 1, 2, 1, &id),
        graph_lite_remove_node(g.get(), 1),
        graph_lite_set_int(g.get(), GRAPH_LITE_NODE, 1, "name", 1),
        graph_lite_remove_property(g.get(), GRAPH_LITE_NODE, 1, "name"),
        graph_lite_batch_apply(g.get(), batch, nullptr),
        graph_lite_snapshot(g.get(), &snap),
        graph_lite_reserve_node_ids(g.get(), 1, &id),
        graph_lite_compact(g.get()),
    };
    refused_lock = nullptr;
    graph_lite_batch_destroy(batch);
    for (size_t i = 0; i < refused.size(); ++i)
        EXPECT_EQ(refused[i], GRAPH_LITE_ERR_OUT_OF_MEMORY) << "call " << i;
    EXPECT_EQ(dump(g.get(), kKeys), before);
}
#endif

} // namespace
