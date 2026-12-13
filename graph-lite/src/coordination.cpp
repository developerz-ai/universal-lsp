// Snapshots, reservations and off-thread compaction: the entry points other
// threads may call on a writable graph, and the WriteScope every write holds.
#include "coordination.hpp"

#include "graph-lite.h"

#include <cassert>
#include <limits>

namespace graph_lite::internal {
namespace {

template <typename Fn>
graph_lite_status guarded(Fn&& fn) {
    try {
        return fn();
    } catch (...) {
        return GRAPH_LITE_ERR_OUT_OF_MEMORY;
    }
}

// One more reference to a read-only handle, or a CapacityError when the
// count is at its limit: a wrapped count would free a handle still in use.
void retain(const graph_lite_graph& snapshot) {
    uint32_t refs = snapshot.refs.load(std::memory_order_relaxed);
    do {
        if (refs == std::numeric_limits<uint32_t>::max())
            throw CapacityError("graph-lite: snapshot reference count exhausted");
    } while (!snapshot.refs.compare_exchange_weak(refs, refs + 1, std::memory_order_relaxed));
}

// A new reference to a frozen copy of the graph as it is now. Caller holds
// the mutex; reuses the cached copy while no write or reservation happened
// since (both drop the cache).
SnapshotRef acquire_snapshot(const graph_lite_graph& graph) {
    Coordination& coord = *graph.coordination;
    if (!coord.cached || coord.cached_version != coord.version) {
        auto copy = std::make_unique<graph_lite_graph>();
        copy->store = graph.store;
        copy->properties = graph.properties;
        // Reserved ids are issued: a save of the copy must not hand them out
        // again. The copy is private until published, so this is safe.
        const auto [next_node, next_edge] = issued_ids(graph);
        copy->store.reserve_ids(next_node, next_edge);
        copy->read_only = true;
        coord.cached.reset(copy.release()); // refs == 1: the cache's
        coord.cached_version = coord.version;
    }
    retain(*coord.cached);
    return SnapshotRef(coord.cached.get());
}

// Under the mutex, on the writer's thread. A failure discards the
// compaction: the graph stays as it is and the next one will try again.
void install_pending(graph_lite_graph& graph) noexcept {
    Coordination& coord = *graph.coordination;
    const std::unique_ptr<PendingCompaction> pending = std::move(coord.pending);
    if (!pending)
        return;
    try {
        Store next;
        std::vector<uint32_t> node_remap;
        std::vector<uint32_t> edge_remap;
        if (!graph.store.rebase(pending->source->store, std::move(pending->built), next, node_remap,
                                edge_remap))
            return;
        // Owners dead since the snapshot had their cells erased at removal,
        // so every cell left has a new slot; strings stay where they are.
        PropertyLayout layout =
            graph.properties.remapped(node_remap, next.node_slots(), edge_remap, next.edge_slots());
        graph.store = std::move(next);
        graph.properties.adopt(std::move(layout));
    } catch (...) {
        // Discarded, not retried: the write that triggered the install must
        // still run, and the next graph_lite_compact builds afresh. Counted,
        // so a debugger can see an install that never lands.
        ++coord.dropped_compactions;
    }
}

graph_lite_status reserve(graph_lite_graph* g, uint64_t count, graph_lite_id* out_first,
                          bool nodes) {
    if (!g || !out_first || count == 0)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    if (g->read_only)
        return GRAPH_LITE_ERR_READ_ONLY;
    return guarded([&] {
        Coordination& coord = *g->coordination;
        const std::lock_guard<std::mutex> lock(coord.mutex);
        uint64_t& counter = nodes ? coord.next_node_id : coord.next_edge_id;
        const uint64_t first =
            std::max(counter, nodes ? g->store.next_node_id() : g->store.next_edge_id());
        if (count > std::numeric_limits<uint64_t>::max() - first)
            return GRAPH_LITE_ERR_INVALID_ARGUMENT;
        (nodes ? coord.reserved_nodes : coord.reserved_edges).add(first, count);
        counter = first + count;
        coord.cached.reset(); // its id counters predate this reservation
        *out_first = first;
        return GRAPH_LITE_OK;
    });
}

} // namespace

std::pair<uint64_t, uint64_t> issued_ids(const graph_lite_graph& graph) noexcept {
    const Coordination& coord = *graph.coordination;
    return {std::max(coord.next_node_id, graph.store.next_node_id()),
            std::max(coord.next_edge_id, graph.store.next_edge_id())};
}

std::unique_ptr<PendingCompaction> build_pending(graph_lite_graph& graph) {
    Coordination& coord = *graph.coordination;
    auto pending = std::make_unique<PendingCompaction>();
    {
        const std::lock_guard<std::mutex> lock(coord.mutex);
        pending->source = acquire_snapshot(graph);
        pending->version = coord.version;
    }
    // The expensive part, holding nothing: the snapshot is immutable and its
    // base is shared read-only.
    pending->built = pending->source->store.build_compaction();
    return pending;
}

bool offer_pending(graph_lite_graph& graph, std::unique_ptr<PendingCompaction> built) {
    Coordination& coord = *graph.coordination;
    const std::lock_guard<std::mutex> lock(coord.mutex);
    if (built->source->store.shared_base() != graph.store.shared_base())
        return false; // the writer replaced the base: the install would refuse it
    if (coord.pending && coord.pending->version >= built->version)
        return false; // a build of a newer (or the same) state is queued
    coord.pending = std::move(built);
    return true;
}

void release_snapshot(graph_lite_graph* snapshot) noexcept {
    if (snapshot && snapshot->refs.fetch_sub(1, std::memory_order_acq_rel) == 1)
        delete snapshot;
}

WriteScope::WriteScope(graph_lite_graph& graph) : graph_(graph), lock_(graph.coordination->mutex) {
    assert(!graph.read_only && "writes on a read-only handle are refused at the seam");
    install_pending(graph);
    Coordination& coord = *graph.coordination;
    graph.store.reserve_ids(coord.next_node_id, coord.next_edge_id);
}

WriteScope::~WriteScope() {
    Coordination& coord = *graph_.coordination;
    coord.next_node_id = std::max(coord.next_node_id, graph_.store.next_node_id());
    coord.next_edge_id = std::max(coord.next_edge_id, graph_.store.next_edge_id());
    ++coord.version;
    // Stale now: only callers' references may keep that copy alive. Freed
    // here, under the lock, when the cache held the last one.
    coord.cached.reset();
}

} // namespace graph_lite::internal

graph_lite_graph::graph_lite_graph() = default;
graph_lite_graph::~graph_lite_graph() = default;

using graph_lite::internal::Coordination;
using graph_lite::internal::guarded;
using graph_lite::internal::SnapshotRef;

extern "C" {

graph_lite_status graph_lite_snapshot(const graph_lite_graph* g, graph_lite_graph** out_ro) {
    if (!g || !out_ro)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    if (g->read_only) { // frozen already: another reference to the same handle
        return guarded([&] {
            graph_lite::internal::retain(*g);
            *out_ro = const_cast<graph_lite_graph*>(g);
            return GRAPH_LITE_OK;
        });
    }
    return guarded([&] {
        const std::lock_guard<std::mutex> lock(g->coordination->mutex);
        *out_ro = graph_lite::internal::acquire_snapshot(*g).release();
        return GRAPH_LITE_OK;
    });
}

graph_lite_status graph_lite_reserve_node_ids(graph_lite_graph* g, uint64_t count,
                                              graph_lite_id* out_first) {
    return graph_lite::internal::reserve(g, count, out_first, true);
}

graph_lite_status graph_lite_reserve_edge_ids(graph_lite_graph* g, uint64_t count,
                                              graph_lite_id* out_first) {
    return graph_lite::internal::reserve(g, count, out_first, false);
}

graph_lite_status graph_lite_compaction_debt(const graph_lite_graph* g, double* out_ratio) {
    if (!g || !out_ratio)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded([&] {
        std::unique_lock<std::mutex> lock;
        if (!g->read_only)
            lock = std::unique_lock<std::mutex>(g->coordination->mutex);
        const uint64_t base = g->store.base_size();
        *out_ratio = static_cast<double>(g->store.pending_work()) /
                     static_cast<double>(base == 0 ? 1 : base);
        return GRAPH_LITE_OK;
    });
}

graph_lite_status graph_lite_compact(graph_lite_graph* g) {
    if (!g)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    if (g->read_only)
        return GRAPH_LITE_ERR_READ_ONLY;
    return guarded([&] {
        // Not queued means superseded: still a success for the caller.
        (void)graph_lite::internal::offer_pending(*g, graph_lite::internal::build_pending(*g));
        return GRAPH_LITE_OK;
    });
}

} // extern "C"
