/*
 * graph-lite/walk.h — cursors, native traversal and path queries.
 *
 * Part of the graph-lite C ABI. Embedders include graph-lite.h, never this
 * file directly: the umbrella is the single supported include
 * (docs/architecture/decisions/0008-graph-lite-thread-contract-snapshot-batch.md).
 */
#ifndef GRAPH_LITE_WALK_H
#define GRAPH_LITE_WALK_H

#include "core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------ *
 * Cursors (additive)
 *
 * A cursor iterates ids through an opaque, caller-owned handle: created with
 * graph_lite_cursor_open(), released exactly once with
 * graph_lite_cursor_destroy(). There are no callbacks.
 *
 * SNAPSHOT  Open copies the ids it will yield. The cursor is independent of
 *           any later mutation of the graph and outlives it: the graph may be
 *           changed or destroyed while a cursor is still being read.
 *
 * ORDER     NODES, EDGES, OUT_EDGES and IN_EDGES yield ids ascending.
 *           OUT_NEIGHBORS and IN_NEIGHBORS yield neighbor NODE ids in
 *           unspecified order, repeating a node once per parallel edge.
 *
 * ------------------------------------------------------------------------ */

/* Opaque handle. One cursor is not safe for concurrent use. */
typedef struct graph_lite_cursor graph_lite_cursor;

/* What a cursor iterates. NODES and EDGES cover the whole graph; the other
 * kinds are relative to one node. */
typedef enum graph_lite_cursor_kind {
    GRAPH_LITE_CURSOR_NODES = 0,
    GRAPH_LITE_CURSOR_EDGES = 1,
    GRAPH_LITE_CURSOR_OUT_EDGES = 2,
    GRAPH_LITE_CURSOR_IN_EDGES = 3,
    GRAPH_LITE_CURSOR_OUT_NEIGHBORS = 4,
    GRAPH_LITE_CURSOR_IN_NEIGHBORS = 5,
    GRAPH_LITE_CURSOR_KIND_FORCE_INT = 0x7fffffff
} graph_lite_cursor_kind;

/* Opens a cursor over a snapshot taken now. `node` is ignored for NODES and
 * EDGES; for the other kinds it names the node, and NOT_FOUND is returned if it
 * is 0 or absent. NULL g or out, or an unknown kind -> INVALID_ARGUMENT.
 * Allocation failure -> OUT_OF_MEMORY. *out is set on success only. */
GRAPH_LITE_API
graph_lite_status graph_lite_cursor_open(const graph_lite_graph* g, graph_lite_cursor_kind kind,
                                         graph_lite_id node, graph_lite_cursor** out);

/* Writes the next id to *out_id. At exhaustion returns GRAPH_LITE_ERR_END and
 * leaves *out_id untouched. NULL c or out_id -> INVALID_ARGUMENT. */
GRAPH_LITE_API
graph_lite_status graph_lite_cursor_next(graph_lite_cursor* c, graph_lite_id* out_id);

/* Copies ALL remaining ids into buf (cap entries). *count is ALWAYS the required
 * size; cap < required returns BUFFER_TOO_SMALL without writing or advancing.
 * buf may be NULL only with cap == 0 (size query); NULL c or count is invalid.
 * On success the cursor is at its end. */
GRAPH_LITE_API
graph_lite_status graph_lite_cursor_drain(graph_lite_cursor* c, graph_lite_id* buf, uint64_t cap,
                                          uint64_t* count);

/* Releases a cursor. NULL is accepted and ignored. */
GRAPH_LITE_API
void graph_lite_cursor_destroy(graph_lite_cursor* c);

/* ------------------------------------------------------------------------ *
 * Traversal
 *
 * A traversal snapshots its result at open, yields node ids through an opaque
 * handle, and may outlive mutation. `max_depth` / `max_results` use UINT64_MAX
 * for no limit. The start node bypasses the node-tag filter at depth 0; each
 * later candidate must match edge tag then destination node tag. A nonzero
 * filter flag requires an exact tag match; a node is yielded at most once.
 * ------------------------------------------------------------------------ */

typedef struct graph_lite_traversal graph_lite_traversal;

typedef enum graph_lite_walk_order {
    GRAPH_LITE_WALK_BREADTH_FIRST = 0,
    GRAPH_LITE_WALK_DEPTH_FIRST = 1,
    GRAPH_LITE_WALK_ORDER_FORCE_INT = 0x7fffffff
} graph_lite_walk_order;

typedef enum graph_lite_walk_direction {
    GRAPH_LITE_WALK_FORWARD = 0,
    GRAPH_LITE_WALK_REVERSE = 1,
    GRAPH_LITE_WALK_DIRECTION_FORCE_INT = 0x7fffffff
} graph_lite_walk_direction;

/* Opens and computes a native walk. NULL graph/out, unknown order/direction,
 * or a missing start node -> INVALID_ARGUMENT or NOT_FOUND. Allocation failure
 * -> OUT_OF_MEMORY. *out is set on success only. */
GRAPH_LITE_API graph_lite_status graph_lite_traversal_open(
    const graph_lite_graph* graph, graph_lite_id start, graph_lite_walk_order order,
    graph_lite_walk_direction direction, int filter_node_tag, graph_lite_tag node_tag,
    int filter_edge_tag, graph_lite_tag edge_tag, uint64_t max_depth, uint64_t max_results,
    graph_lite_traversal** out);

/* Writes the next admitted node id; exhaustion returns GRAPH_LITE_ERR_END. */
GRAPH_LITE_API
graph_lite_status graph_lite_traversal_next(graph_lite_traversal* traversal, graph_lite_id* out_id);

/* Writes 1 when a depth or result limit prevented an otherwise admissible
 * candidate, otherwise 0. NULL argument -> INVALID_ARGUMENT. */
GRAPH_LITE_API
graph_lite_status graph_lite_traversal_partial(const graph_lite_traversal* traversal,
                                               int* out_partial);

/* Releases a traversal. NULL is accepted and ignored. */
GRAPH_LITE_API
void graph_lite_traversal_destroy(graph_lite_traversal* traversal);

/* ------------------------------------------------------------------------ *
 * Paths
 *
 * Path queries follow one adjacency direction; each edge and then its next
 * node must pass the tag filters. Missing endpoints -> NOT_FOUND; start equal
 * to target yields that one-node path regardless of node filter.
 *
 * `buffer` holds node ids start through target. `out_count` is required and
 * always set on success. cap too small -> BUFFER_TOO_SMALL, buffer untouched;
 * cap 0 with NULL buffer is the size query, NULL with cap > 0 is invalid. No
 * admissible route -> NO_PATH with *out_count zero.
 * ------------------------------------------------------------------------ */

/* Returns one admissible path; its hop count is not specified. */
GRAPH_LITE_API graph_lite_status graph_lite_any_path(const graph_lite_graph* graph,
                                                     graph_lite_id start, graph_lite_id target,
                                                     graph_lite_walk_direction direction,
                                                     int filter_node_tag, graph_lite_tag node_tag,
                                                     int filter_edge_tag, graph_lite_tag edge_tag,
                                                     graph_lite_id* buffer, uint64_t capacity,
                                                     uint64_t* out_count);

/* Returns an admissible path with the fewest edges (unweighted shortest path). */
GRAPH_LITE_API graph_lite_status
graph_lite_shortest_path(const graph_lite_graph* graph, graph_lite_id start, graph_lite_id target,
                         graph_lite_walk_direction direction, int filter_node_tag,
                         graph_lite_tag node_tag, int filter_edge_tag, graph_lite_tag edge_tag,
                         graph_lite_id* buffer, uint64_t capacity, uint64_t* out_count);

/* ------------------------------------------------------------------------ *
 * Filters (additive)
 *
 * A filter is an opaque, caller-owned set of admitted node tags and admitted
 * edge tags. An empty set admits every tag; a non-empty one admits exactly its
 * members. Adding a tag twice is harmless. A NULL filter admits everything.
 * Every filtered entry point applies it as the single-tag walks do: an edge
 * must pass the edge set, then the node it leads to the node set; a start node
 * is admitted regardless. A filter is read, never changed, by the calls that
 * take it, so one filter may serve many threads at once once it is built.
 * ------------------------------------------------------------------------ */

typedef struct graph_lite_filter graph_lite_filter;

/* *out is set on success only. Release with graph_lite_filter_destroy. */
GRAPH_LITE_API
graph_lite_status graph_lite_filter_create(graph_lite_filter** out);

/* NULL is accepted and ignored. */
GRAPH_LITE_API
void graph_lite_filter_destroy(graph_lite_filter* filter);

GRAPH_LITE_API
graph_lite_status graph_lite_filter_add_node_tag(graph_lite_filter* filter, graph_lite_tag tag);
GRAPH_LITE_API
graph_lite_status graph_lite_filter_add_edge_tag(graph_lite_filter* filter, graph_lite_tag tag);

/* graph_lite_traversal_open with a tag-set filter in place of the single-tag
 * arguments. Same contract otherwise. */
GRAPH_LITE_API graph_lite_status graph_lite_traversal_open_filtered(
    const graph_lite_graph* graph, graph_lite_id start, graph_lite_walk_order order,
    graph_lite_walk_direction direction, const graph_lite_filter* filter, uint64_t max_depth,
    uint64_t max_results, graph_lite_traversal** out);

/* graph_lite_shortest_path with a tag-set filter. Same contract otherwise. */
GRAPH_LITE_API graph_lite_status graph_lite_shortest_path_filtered(
    const graph_lite_graph* graph, graph_lite_id start, graph_lite_id target,
    graph_lite_walk_direction direction, const graph_lite_filter* filter, graph_lite_id* buffer,
    uint64_t capacity, uint64_t* out_count);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* GRAPH_LITE_WALK_H */
