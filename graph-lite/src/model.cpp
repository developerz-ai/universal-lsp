// The node/edge model behind the C ABI in graph-lite.h.
//
// This file owns the C seam for the model surface — create/destroy, add/remove,
// tags, edge info, counts, edge-id listing — and the property surface. The
// adjacency itself lives in the store (src/store.hpp): a CSR base plus an
// overlay, with stable ids issued from two separate monotonic counters that
// start at 1 and only go up, so an id is never reused after removal and a
// caller's id is either the thing it always named or NOT_FOUND.
//
// Identity — unknown id, missing endpoint — is decided by the store, next to
// the indexes it owns; this seam validates only what the store cannot see: the
// null handle, the null out-parameter, the property kind. One seam per
// invariant keeps "where would this be checked" answerable.
//
// Layout: adjacency lives in the store; properties live in their own columns
// (src/columns.hpp) keyed by owner dense index, so a walk of the adjacency never
// touches property storage. Adds give the graph its chance to compact first.
//
// Order at every mutating entry: existence, then maintenance, then the dense
// index. A miss is NOT_FOUND whatever maintenance would cost (it may be refused
// for memory), and maintenance may move dense indices, so they are resolved
// only after it.
//
// Tags are opaque 64-bit values. They are stored and compared by == in callers'
// code; nothing here inspects, registers or validates one.

#include "graph-lite.h"

#include "coordination.hpp"
#include "store.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

namespace {

using graph_lite::internal::Cell;
using graph_lite::internal::kNoIndex;
using graph_lite::internal::Store;
using graph_lite::internal::WriteScope;

bool valid_kind(graph_lite_kind kind) {
    return kind == GRAPH_LITE_NODE || kind == GRAPH_LITE_EDGE;
}

// Runs fn, turning a failure into the status the ABI promises. No exception may
// cross an extern "C" boundary, and allocation failure is not the only one the
// store can raise (a size limit surfaces as length_error) — anything escaping
// the call maps to OOM, the one status an embedder can act on.
template <typename Fn>
graph_lite_status guarded(Fn&& fn) {
    try {
        return fn();
    } catch (...) {
        return GRAPH_LITE_ERR_OUT_OF_MEMORY;
    }
}

// Every write on a writable graph: refuses a read-only handle, then runs fn
// inside the WriteScope that other threads' snapshots and reservations
// synchronize with (coordination.hpp). Arguments are validated before this.
template <typename Fn>
graph_lite_status write(graph_lite_graph* g, Fn&& fn) {
    if (g->read_only)
        return GRAPH_LITE_ERR_READ_ONLY;
    return guarded([&] {
        const WriteScope scope(*g);
        return fn();
    });
}

// The C seam counts buffer entries in size_t, the store in uint64_t. Those are
// distinct types wherever size_t is `unsigned long` and uint64_t `unsigned long
// long` (macOS), so the count crosses by value, never through a pointer cast.
// Seeded from *count so a NOT_FOUND, which the store leaves unwritten, leaves the
// caller's value unwritten too.
graph_lite_status list_edges(const Store& store,
                             graph_lite_status (Store::*list)(graph_lite_id, graph_lite_id*,
                                                              uint64_t, uint64_t*) const noexcept,
                             graph_lite_id node, graph_lite_id* buf, size_t cap, size_t* count) {
    uint64_t required = *count;
    const graph_lite_status status = (store.*list)(node, buf, cap, &required);
    *count = static_cast<size_t>(required);
    return status;
}

graph_lite_status set_property(graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                               const char* key, const char* string_value, Cell cell) {
    if (!g || !key || !valid_kind(kind))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    if (cell.kind == GRAPH_LITE_VALUE_STRING && !string_value)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return write(g, [&] {
        if (g->owner_dense(kind, id) == kNoIndex)
            return GRAPH_LITE_ERR_NOT_FOUND;
        g->maintain();
        const uint32_t owner = g->owner_dense(kind, id); // maintenance may move it
        g->properties.set(static_cast<unsigned>(kind), owner, g->owner_slots(kind), key, cell,
                          string_value);
        return GRAPH_LITE_OK;
    });
}

// Looks up a property into *cell. Never allocates: reads run under
// tests/graph-lite/model_properties_test.cpp's allocation ban.
graph_lite_status find_property(const graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                                const char* key, const void* out, Cell* cell) {
    if (!g || !key || !out || !valid_kind(kind))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    const uint32_t owner = g->owner_dense(kind, id);
    if (owner == kNoIndex || !g->properties.find(static_cast<unsigned>(kind), owner, key, cell))
        return GRAPH_LITE_ERR_NOT_FOUND;
    return GRAPH_LITE_OK;
}

// Reads a non-string property whose payload is the bit pattern of T.
template <typename T>
graph_lite_status get_typed(const graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                            const char* key, graph_lite_value_kind want, T* out) {
    Cell cell;
    const graph_lite_status status = find_property(g, kind, id, key, out, &cell);
    if (status != GRAPH_LITE_OK)
        return status;
    if (cell.kind != want)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    static_assert(sizeof(T) == sizeof(cell.payload));
    std::memcpy(out, &cell.payload, sizeof(T));
    return GRAPH_LITE_OK;
}

Cell cell_of(graph_lite_value_kind kind, uint64_t payload) {
    return Cell{static_cast<uint8_t>(kind), payload};
}

} // namespace

extern "C" {

graph_lite_status graph_lite_graph_create(graph_lite_graph** out) {
    if (!out)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded([&] {
        auto graph = std::make_unique<graph_lite_graph>();
        graph->coordination = std::make_unique<graph_lite::internal::Coordination>();
        *out = graph.release();
        return GRAPH_LITE_OK;
    });
}

void graph_lite_graph_destroy(graph_lite_graph* g) {
    if (g && g->read_only)
        graph_lite::internal::release_snapshot(g); // one reference of several
    else
        delete g;
}

graph_lite_status graph_lite_add_node(graph_lite_graph* g, graph_lite_tag tag,
                                      graph_lite_id* out_id) {
    if (!g || !out_id)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return write(g, [&] {
        g->maintain();
        return g->store.node_add(tag, out_id);
    });
}

graph_lite_status graph_lite_remove_node(graph_lite_graph* g, graph_lite_id id) {
    if (!g)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    // Maintenance and the degree records allocate first; a refusal there is
    // OOM with nothing changed. Then, without allocating: the properties of
    // the node and of every incident edge are dropped (string bytes freed at
    // once), and the store tombstones the lot. Tombstones count toward
    // compaction, which this call's successors run even if nothing is added.
    return write(g, [&] {
        if (!g->store.has_node(id))
            return GRAPH_LITE_ERR_NOT_FOUND;
        g->maintain();
        const uint32_t node = g->store.node_dense(id); // maintenance may move it
        g->store.prepare_node_remove(node);
        const auto drop = [g](uint32_t, uint32_t edge) noexcept {
            g->properties.erase_owner(GRAPH_LITE_EDGE, edge);
        };
        if (g->properties.any(GRAPH_LITE_EDGE)) {
            g->store.for_each_adjacent<true>(node, drop);
            g->store.for_each_adjacent<false>(node, drop);
        }
        g->properties.erase_owner(GRAPH_LITE_NODE, node);
        g->store.commit_node_remove(node);
        return GRAPH_LITE_OK;
    });
}

graph_lite_status graph_lite_node_tag(const graph_lite_graph* g, graph_lite_id id,
                                      graph_lite_tag* out_tag) {
    if (!g || !out_tag)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return g->store.node_type(id, out_tag);
}

graph_lite_status graph_lite_add_edge(graph_lite_graph* g, graph_lite_id from, graph_lite_id to,
                                      graph_lite_tag tag, graph_lite_id* out_id) {
    if (!g || !out_id)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return write(g, [&] {
        uint32_t source = g->store.node_dense(from);
        uint32_t target = g->store.node_dense(to);
        if (source == kNoIndex || target == kNoIndex)
            return GRAPH_LITE_ERR_NOT_FOUND;
        if (g->maintain()) {
            source = g->store.node_dense(from);
            target = g->store.node_dense(to);
        }
        return g->store.edge_add(source, target, tag, out_id);
    });
}

graph_lite_status graph_lite_remove_edge(graph_lite_graph* g, graph_lite_id id) {
    if (!g)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return write(g, [&] {
        if (!g->store.has_edge(id))
            return GRAPH_LITE_ERR_NOT_FOUND;
        g->maintain();
        const uint32_t edge = g->store.edge_dense(id); // maintenance may move it
        g->store.prepare_edge_remove(edge);
        g->properties.erase_owner(GRAPH_LITE_EDGE, edge); // its properties die with it
        g->store.commit_edge_remove(edge);
        return GRAPH_LITE_OK;
    });
}

graph_lite_status graph_lite_edge_info(const graph_lite_graph* g, graph_lite_id id,
                                       graph_lite_id* from, graph_lite_id* to,
                                       graph_lite_tag* tag) {
    if (!g)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return g->store.edge_info(id, from, to, tag);
}

size_t graph_lite_node_count(const graph_lite_graph* g) {
    return g ? g->store.node_count() : 0;
}

size_t graph_lite_edge_count(const graph_lite_graph* g) {
    return g ? g->store.edge_count() : 0;
}

graph_lite_status graph_lite_out_edges(const graph_lite_graph* g, graph_lite_id node,
                                       graph_lite_id* buf, size_t cap, size_t* count) {
    if (!g || !count || (!buf && cap != 0))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return list_edges(g->store, &Store::out_edge_ids, node, buf, cap, count);
}

graph_lite_status graph_lite_in_edges(const graph_lite_graph* g, graph_lite_id node,
                                      graph_lite_id* buf, size_t cap, size_t* count) {
    if (!g || !count || (!buf && cap != 0))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return list_edges(g->store, &Store::in_edge_ids, node, buf, cap, count);
}

graph_lite_status graph_lite_set_int(graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                                     const char* key, int64_t value) {
    return guarded([&] {
        return set_property(g, kind, id, key, nullptr,
                            cell_of(GRAPH_LITE_VALUE_INT, static_cast<uint64_t>(value)));
    });
}

graph_lite_status graph_lite_set_double(graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                                        const char* key, double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return guarded([&] {
        return set_property(g, kind, id, key, nullptr, cell_of(GRAPH_LITE_VALUE_DOUBLE, bits));
    });
}

graph_lite_status graph_lite_set_bool(graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                                      const char* key, int value) {
    return guarded([&] {
        return set_property(g, kind, id, key, nullptr,
                            cell_of(GRAPH_LITE_VALUE_BOOL, value != 0 ? 1 : 0));
    });
}

graph_lite_status graph_lite_set_string(graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                                        const char* key, const char* value) {
    return guarded(
        [&] { return set_property(g, kind, id, key, value, cell_of(GRAPH_LITE_VALUE_STRING, 0)); });
}

graph_lite_status graph_lite_property_kind(const graph_lite_graph* g, graph_lite_kind kind,
                                           graph_lite_id id, const char* key,
                                           graph_lite_value_kind* out) {
    Cell cell;
    const graph_lite_status status = find_property(g, kind, id, key, out, &cell);
    if (status != GRAPH_LITE_OK)
        return status;
    *out = static_cast<graph_lite_value_kind>(cell.kind);
    return GRAPH_LITE_OK;
}

graph_lite_status graph_lite_get_int(const graph_lite_graph* g, graph_lite_kind kind,
                                     graph_lite_id id, const char* key, int64_t* out) {
    return get_typed(g, kind, id, key, GRAPH_LITE_VALUE_INT, out);
}

graph_lite_status graph_lite_get_double(const graph_lite_graph* g, graph_lite_kind kind,
                                        graph_lite_id id, const char* key, double* out) {
    return get_typed(g, kind, id, key, GRAPH_LITE_VALUE_DOUBLE, out);
}

graph_lite_status graph_lite_get_bool(const graph_lite_graph* g, graph_lite_kind kind,
                                      graph_lite_id id, const char* key, int* out) {
    uint64_t flag = 0;
    if (!out)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    const graph_lite_status status = get_typed(g, kind, id, key, GRAPH_LITE_VALUE_BOOL, &flag);
    if (status == GRAPH_LITE_OK)
        *out = flag != 0 ? 1 : 0;
    return status;
}

graph_lite_status graph_lite_get_string(const graph_lite_graph* g, graph_lite_kind kind,
                                        graph_lite_id id, const char* key, char* buf, size_t cap,
                                        size_t* len) {
    Cell cell;
    const graph_lite_status status = find_property(g, kind, id, key, len, &cell);
    if (status != GRAPH_LITE_OK)
        return status;
    if (cell.kind != GRAPH_LITE_VALUE_STRING || (!buf && cap != 0))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    const char* text = g->properties.text(cell.payload);
    const size_t size = std::strlen(text);
    *len = size;
    if (cap < size + 1)
        return GRAPH_LITE_ERR_BUFFER_TOO_SMALL;
    std::copy(text, text + size + 1, buf);
    return GRAPH_LITE_OK;
}

graph_lite_status graph_lite_remove_property(graph_lite_graph* g, graph_lite_kind kind,
                                             graph_lite_id id, const char* key) {
    if (!g || !key || !valid_kind(kind))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    // Never allocates: an erased cell frees its string at once, and the run
    // entry it leaves is churn the next write's maintenance reclaims.
    return write(g, [&] {
        const uint32_t owner = g->owner_dense(kind, id);
        if (owner == kNoIndex || !g->properties.erase(static_cast<unsigned>(kind), owner, key))
            return GRAPH_LITE_ERR_NOT_FOUND;
        return GRAPH_LITE_OK;
    });
}

} // extern "C"
