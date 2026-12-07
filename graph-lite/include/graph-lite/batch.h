/*
 * graph-lite/batch.h — concurrency: read-only snapshots, id reservation,
 * off-graph batches and embedder-driven compaction.
 *
 * Part of the graph-lite C ABI. Embedders include graph-lite.h, never this
 * file directly: the umbrella is the single supported include
 * (docs/architecture/decisions/0008-graph-lite-thread-contract-snapshot-batch.md).
 *
 * THREAD CONTRACT (docs/graph-lite/README.md, Concurrency)
 *   - A read-only handle from graph_lite_snapshot: any number of threads, at
 *     the same time as the writer, a compactor and each other.
 *   - graph_lite_snapshot, graph_lite_reserve_node_ids / _edge_ids,
 *     graph_lite_compaction_debt and graph_lite_compact: any thread, at the same
 *     time as the writer and each other.
 *   - A batch: built on any one thread, touching no graph.
 *   - Everything else on a writable handle — every write and every read — is
 *     the single writer's: the caller serializes it.
 *   The library never spawns a thread and holds no lock across a return.
 */
#ifndef GRAPH_LITE_BATCH_H
#define GRAPH_LITE_BATCH_H

#include "core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------ *
 * Snapshots
 *
 * A snapshot is a READ-ONLY graph handle frozen at the moment of the call.
 * Every read entry point accepts it (counts, tags, adjacency, properties,
 * cursors, traversal, paths, algorithms, save); every write entry point
 * returns GRAPH_LITE_ERR_READ_ONLY. Later writes and compactions of the source
 * never change what it answers. Release it with graph_lite_graph_destroy, once
 * per successful call; it may outlive its source.
 *
 * Calls with no write in between may return the same handle; each still needs
 * its own destroy. A snapshot pins the memory of the state it froze: release
 * it when the reads are done.
 * ------------------------------------------------------------------------ */

/* NULL g or out_ro -> INVALID_ARGUMENT; allocation failure, or a handle
 * already holding 2^32 - 1 references -> OUT_OF_MEMORY. A snapshot of a
 * read-only handle is that handle again. *out_ro is set on success only. */
GRAPH_LITE_API
graph_lite_status graph_lite_snapshot(const graph_lite_graph* g, graph_lite_graph** out_ro);

/* ------------------------------------------------------------------------ *
 * Id reservation
 *
 * Reserves `count` consecutive ids, the first written to *out_first. A
 * reserved id is issued to nothing else, ever; it becomes live only when a
 * batch adds it, and one that is never added is simply never live.
 * Reservations are not saved: after a load, unapplied ones are void.
 *
 * count 0, NULL g or out_first, or an id space that would overflow ->
 * INVALID_ARGUMENT; a read-only handle -> READ_ONLY.
 * ------------------------------------------------------------------------ */

GRAPH_LITE_API
graph_lite_status graph_lite_reserve_node_ids(graph_lite_graph* g, uint64_t count,
                                              graph_lite_id* out_first);
GRAPH_LITE_API
graph_lite_status graph_lite_reserve_edge_ids(graph_lite_graph* g, uint64_t count,
                                              graph_lite_id* out_first);

/* ------------------------------------------------------------------------ *
 * Batches
 *
 * A batch is an ordered list of operations recorded without touching any
 * graph; graph_lite_batch_apply runs them against one graph, all or nothing.
 * Recording validates only what needs no graph: id 0 (an operation's own id
 * or an edge endpoint), NULL key or string, unknown kind -> INVALID_ARGUMENT.
 * Strings are copied.
 *
 * Applying, in recorded order:
 *   add_node / add_edge   the id must come from a reservation on THIS graph
 *                         and not be live or used -> else INVALID_ARGUMENT;
 *                         edge endpoints must be live at that point (in the
 *                         graph or added earlier in the batch, not removed)
 *                         -> else NOT_FOUND.
 *   remove_node / _edge   the entity must be live at that point -> NOT_FOUND.
 *                         A node removal cascades to its edges, as
 *                         graph_lite_remove_node does.
 *   set_*                 the owner must be live at that point -> NOT_FOUND.
 * Any failure leaves the graph exactly as it was, and `error_op` (optional)
 * receives the zero-based index of the refused operation. "As it was" is
 * every answer a read gives; maintenance is outside it. Like any write, an
 * apply first installs a finished compaction (graph_lite_compact) or compacts
 * at debt 1.0, and that stands even when the batch is refused: it changes
 * graph_lite_compaction_debt and memory use, never an answer. On success the
 * batch is unchanged and reusable, but its adds are now used ids.
 *
 * A batch larger than the graph's frozen base, or any batch on an empty
 * graph, is applied as a bulk build: one counting-sort pass into a new base
 * instead of one overlay append per entity.
 * ------------------------------------------------------------------------ */

typedef struct graph_lite_batch graph_lite_batch;

/* *out is set on success only. Release with graph_lite_batch_destroy. */
GRAPH_LITE_API
graph_lite_status graph_lite_batch_create(graph_lite_batch** out);

/* NULL is accepted and ignored. */
GRAPH_LITE_API
void graph_lite_batch_destroy(graph_lite_batch* b);

/* Number of operations recorded; 0 for NULL. */
GRAPH_LITE_API
uint64_t graph_lite_batch_size(const graph_lite_batch* b);

GRAPH_LITE_API
graph_lite_status graph_lite_batch_add_node(graph_lite_batch* b, graph_lite_id id,
                                            graph_lite_tag tag);
GRAPH_LITE_API
graph_lite_status graph_lite_batch_add_edge(graph_lite_batch* b, graph_lite_id id,
                                            graph_lite_id from, graph_lite_id to,
                                            graph_lite_tag tag);
GRAPH_LITE_API
graph_lite_status graph_lite_batch_remove_node(graph_lite_batch* b, graph_lite_id id);
GRAPH_LITE_API
graph_lite_status graph_lite_batch_remove_edge(graph_lite_batch* b, graph_lite_id id);

GRAPH_LITE_API
graph_lite_status graph_lite_batch_set_int(graph_lite_batch* b, graph_lite_kind kind,
                                           graph_lite_id id, const char* key, int64_t value);
GRAPH_LITE_API
graph_lite_status graph_lite_batch_set_double(graph_lite_batch* b, graph_lite_kind kind,
                                              graph_lite_id id, const char* key, double value);
/* Any nonzero value is stored as true. */
GRAPH_LITE_API
graph_lite_status graph_lite_batch_set_bool(graph_lite_batch* b, graph_lite_kind kind,
                                            graph_lite_id id, const char* key, int value);
GRAPH_LITE_API
graph_lite_status graph_lite_batch_set_string(graph_lite_batch* b, graph_lite_kind kind,
                                              graph_lite_id id, const char* key, const char* value);

/* NULL g or b -> INVALID_ARGUMENT; read-only g -> READ_ONLY; refused
 * operation -> its status (above); allocation failure -> OUT_OF_MEMORY. Only
 * a refused operation sets *error_op. */
GRAPH_LITE_API
graph_lite_status graph_lite_batch_apply(graph_lite_graph* g, const graph_lite_batch* b,
                                         uint64_t* error_op);

/* ------------------------------------------------------------------------ *
 * Compaction
 *
 * Writes land in an overlay on top of a frozen base, and removals leave
 * tombstones; reads pay for both until a compaction folds them into a new
 * base. The writer compacts on its own once the debt reaches 1.0.
 *
 * graph_lite_compaction_debt writes pending overlay entities plus tombstones
 * divided by the base size (base size 0 counts as 1).
 *
 * graph_lite_compact builds a new base from a snapshot, on the CALLING thread
 * and without blocking the writer, then hands it over; the writer's next write
 * installs it, folding in whatever was written meanwhile. Until then reads see
 * the uncompacted state, which answers identically. A compaction that a newer
 * one superseded, or whose base the writer replaced meanwhile, is discarded.
 * Run graph_lite_compact on a thread the embedder owns: the library never
 * starts one. The install takes time linear in the whole graph, under the
 * writer's lock.
 * ------------------------------------------------------------------------ */

GRAPH_LITE_API
graph_lite_status graph_lite_compaction_debt(const graph_lite_graph* g, double* out_ratio);

/* NULL g -> INVALID_ARGUMENT; read-only g -> READ_ONLY; allocation failure ->
 * OUT_OF_MEMORY (the graph is unaffected either way). */
GRAPH_LITE_API
graph_lite_status graph_lite_compact(graph_lite_graph* g);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* GRAPH_LITE_BATCH_H */
