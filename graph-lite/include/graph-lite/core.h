/*
 * graph-lite/core.h — status codes, versions, the graph handle and the node/edge
 * model with its store queries.
 *
 * Part of the graph-lite C ABI. Embedders include graph-lite.h, never this
 * file directly: the umbrella is the single supported include
 * (docs/architecture/decisions/0008-graph-lite-thread-contract-snapshot-batch.md).
 */
#ifndef GRAPH_LITE_CORE_H
#define GRAPH_LITE_CORE_H

#include <stddef.h>
#include <stdint.h>

/* Public entry points. GRAPH_LITE_BUILD is defined only while building
 * graph-lite itself. GRAPH_LITE_STATIC is defined by a build that links the
 * static library (the CMake target sets it for its consumers): on Windows that
 * code neither imports from nor exports out of a DLL. */
#if defined(_WIN32)
#if defined(GRAPH_LITE_STATIC)
#define GRAPH_LITE_API
#elif defined(GRAPH_LITE_BUILD)
#define GRAPH_LITE_API __declspec(dllexport)
#else
#define GRAPH_LITE_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define GRAPH_LITE_API __attribute__((visibility("default")))
#else
#define GRAPH_LITE_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Result codes. Every failure an embedder must tell apart gets its own code —
 * a single "error" collapses reasons that need different handling, and a
 * binding cannot recover a distinction the ABI never made.
 *
 * Additive only: existing values never change meaning.
 */
typedef enum graph_lite_status {
    GRAPH_LITE_OK = 0,
    GRAPH_LITE_ERR_INVALID_ARGUMENT = 1,
    GRAPH_LITE_ERR_OUT_OF_MEMORY = 2,
    GRAPH_LITE_ERR_NOT_FOUND = 3,
    GRAPH_LITE_ERR_IO = 4,
    GRAPH_LITE_ERR_CORRUPT = 5,
    GRAPH_LITE_ERR_VERSION_MISMATCH = 6,
    GRAPH_LITE_ERR_BUFFER_TOO_SMALL = 7,
    /* Iteration is exhausted (graph_lite_cursor_next). Not a failure. */
    GRAPH_LITE_ERR_END = 8,
    /* Both path endpoints exist, but no admissible route connects them. */
    GRAPH_LITE_ERR_NO_PATH = 9,
    /* This operation is unavailable on the current platform. */
    GRAPH_LITE_ERR_UNSUPPORTED = 10,
    /* A write through a read-only handle (graph_lite_snapshot). */
    GRAPH_LITE_ERR_READ_ONLY = 11,

    /* Forces int width so a binding compiled against a different header can pass
     * an unknown code without unspecified conversion behaviour. */
    GRAPH_LITE_STATUS_FORCE_INT = 0x7fffffff
} graph_lite_status;

/* Version of the library actually linked, as three out-parameters. Use
 * graph_lite_check_version() to validate a header/binary pair at startup. Any
 * pointer may be NULL if the caller does not want that component. */
GRAPH_LITE_API
void graph_lite_version(int* major, int* minor, int* patch);

/* Checks that the loaded binary exactly matches the version the embedder was
 * compiled for. Call once at startup with GRAPH_LITE_VERSION_MAJOR, _MINOR,
 * and _PATCH; returns OK on a match or VERSION_MISMATCH otherwise. */
GRAPH_LITE_API
graph_lite_status graph_lite_check_version(int major, int minor, int patch);

/* Version string of the linked library, e.g. "0.1.0". Static storage; the caller
 * does not free it. */
GRAPH_LITE_API
const char* graph_lite_version_string(void);

/* Human-readable text for a status code. Static storage, never NULL — an unknown
 * code returns a string saying so rather than NULL, because a binding that has to
 * null-check an error-message getter will eventually forget. */
GRAPH_LITE_API
const char* graph_lite_status_string(graph_lite_status status);

/*
 * The model — the node/edge surface of docs/graph-lite/README.md.
 *
 * HANDLES  graph_lite_graph is opaque and caller-owned: created with
 *          graph_lite_graph_create(), released exactly once with
 *          graph_lite_graph_destroy(). NULL is a valid argument only where
 *          stated; anything else that cannot proceed fails with
 *          GRAPH_LITE_ERR_INVALID_ARGUMENT.
 *
 * Ids are 64-bit and 0 is never valid (GRAPH_LITE_INVALID_ID). Node ids and edge
 * ids are SEPARATE spaces, each issued from its own counter starting at 1. A
 * counter never goes down and an id is never reused after removal, so an id a
 * caller holds either names the same thing it always did or is NOT_FOUND.
 *
 * A tag is an opaque 64-bit value the caller defines. It is compared with ==
 * and nothing else: no registry, no reserved value (0 and UINT64_MAX are
 * ordinary tags), no validation.
 *
 * OOM      A mutating call that fails with GRAPH_LITE_ERR_OUT_OF_MEMORY leaves
 *          what the graph holds as it was: its nodes, edges, tags and properties,
 *          and the ids it has issued. The same call may be made again. The memory
 *          it keeps for them may differ (graph_lite_graph_memory_usage).
 *
 * ------------------------------------------------------------------------ */

/* Opaque handle. A writable graph has one writer, which the caller
 * serializes; a read-only handle from graph_lite_snapshot serves any number of
 * threads. The full contract is in graph-lite/batch.h. */
typedef struct graph_lite_graph graph_lite_graph;

typedef uint64_t graph_lite_id;
typedef uint64_t graph_lite_tag;

#define GRAPH_LITE_INVALID_ID ((graph_lite_id)0)

/* Which id space an owner id belongs to, for the property entry points. */
typedef enum graph_lite_kind {
    GRAPH_LITE_NODE = 0,
    GRAPH_LITE_EDGE = 1,
    GRAPH_LITE_KIND_FORCE_INT = 0x7fffffff
} graph_lite_kind;

/* The type of value a property currently holds. */
typedef enum graph_lite_value_kind {
    GRAPH_LITE_VALUE_INT = 0,
    GRAPH_LITE_VALUE_DOUBLE = 1,
    GRAPH_LITE_VALUE_BOOL = 2,
    GRAPH_LITE_VALUE_STRING = 3,
    GRAPH_LITE_VALUE_KIND_FORCE_INT = 0x7fffffff
} graph_lite_value_kind;

/* Creates an empty graph. *out is set on success only. Release with
 * graph_lite_graph_destroy. */
GRAPH_LITE_API
graph_lite_status graph_lite_graph_create(graph_lite_graph** out);

/* Releases a graph and everything in it, or one reference to a read-only
 * handle from graph_lite_snapshot. NULL is accepted and ignored. */
GRAPH_LITE_API
void graph_lite_graph_destroy(graph_lite_graph* g);

/* Adds a tagged node; its id goes to *out_id. UINT64_MAX is never issued: OUT_OF_MEMORY. */
GRAPH_LITE_API
graph_lite_status graph_lite_add_node(graph_lite_graph* g, graph_lite_tag tag,
                                      graph_lite_id* out_id);

/* Removes a node. Cascades: every incident edge, in either direction, is
 * removed too, along with the properties of the node and of those edges. NOT_FOUND
 * if the id is 0 or absent. */
GRAPH_LITE_API
graph_lite_status graph_lite_remove_node(graph_lite_graph* g, graph_lite_id id);

/* Reads a node's tag. NOT_FOUND if the id is 0 or absent. */
GRAPH_LITE_API
graph_lite_status graph_lite_node_tag(const graph_lite_graph* g, graph_lite_id id,
                                      graph_lite_tag* out_tag);

/* Adds a directed edge from -> to. NOT_FOUND if either endpoint is absent.
 * Self-loops and parallel edges are allowed. Ids spent: as add_node. */
GRAPH_LITE_API
graph_lite_status graph_lite_add_edge(graph_lite_graph* g, graph_lite_id from, graph_lite_id to,
                                      graph_lite_tag tag, graph_lite_id* out_id);

/* Removes an edge and its properties. NOT_FOUND if the id is 0 or absent. */
GRAPH_LITE_API
graph_lite_status graph_lite_remove_edge(graph_lite_graph* g, graph_lite_id id);

/* Reads an edge's endpoints and tag. Each out pointer is optional (may be NULL).
 * NOT_FOUND if the id is 0 or absent. */
GRAPH_LITE_API
graph_lite_status graph_lite_edge_info(const graph_lite_graph* g, graph_lite_id id,
                                       graph_lite_id* from, graph_lite_id* to, graph_lite_tag* tag);

/* Number of live nodes / edges. 0 for a NULL graph. */
GRAPH_LITE_API
size_t graph_lite_node_count(const graph_lite_graph* g);
GRAPH_LITE_API
size_t graph_lite_edge_count(const graph_lite_graph* g);

/* Lists the ids of the edges leaving / entering a node, ascending, into a
 * caller-owned buffer of cap entries. *count is ALWAYS set to the required size;
 * if cap < required the result is BUFFER_TOO_SMALL and nothing is promised about
 * buf. buf may be NULL when cap == 0 (the size query). A self-loop appears in
 * both lists. NOT_FOUND if the node is 0 or absent. */
GRAPH_LITE_API
graph_lite_status graph_lite_out_edges(const graph_lite_graph* g, graph_lite_id node,
                                       graph_lite_id* buf, size_t cap, size_t* count);
GRAPH_LITE_API
graph_lite_status graph_lite_in_edges(const graph_lite_graph* g, graph_lite_id node,
                                      graph_lite_id* buf, size_t cap, size_t* count);

/* ------------------------------------------------------------------------ *
 * Store queries (additive over the model above)
 *
 * Degrees and neighbor listing read the materialized adjacency directly:
 * both directions are kept contiguous per node (benchmarked in
 * docs/graph-lite/benchmark.md), so these are O(degree) copies. The neighbor
 * functions list NEIGHBOR NODE ids; graph_lite_out_edges /
 * graph_lite_in_edges above list EDGE ids. Queries allocate nothing.
 *
 * THREADS  Single-writer per graph: reads of a writable handle belong to the
 *          writer. Concurrent readers use a snapshot (graph-lite/batch.h).
 * ------------------------------------------------------------------------ */

/* Live edge count per direction for one node. NOT_FOUND if the id is 0 or
 * absent. */
GRAPH_LITE_API
graph_lite_status graph_lite_node_out_degree(const graph_lite_graph* graph, graph_lite_id id,
                                             uint64_t* out_degree);
GRAPH_LITE_API
graph_lite_status graph_lite_node_in_degree(const graph_lite_graph* graph, graph_lite_id id,
                                            uint64_t* out_degree);

/* Copy neighbor NODE ids into buffer. Order is unspecified; sort before
 * comparing. A degree-0 node succeeds with *out_count == 0. NULL buffer with
 * capacity 0 is the size probe (BUFFER_TOO_SMALL); with room for a neighbor it
 * fails INVALID_ARGUMENT after the capacity check. */
GRAPH_LITE_API
graph_lite_status graph_lite_node_out_neighbors(const graph_lite_graph* graph, graph_lite_id id,
                                                graph_lite_id* buffer, uint64_t capacity,
                                                uint64_t* out_count);
GRAPH_LITE_API
graph_lite_status graph_lite_node_in_neighbors(const graph_lite_graph* graph, graph_lite_id id,
                                               graph_lite_id* buffer, uint64_t capacity,
                                               uint64_t* out_count);

/* Footprint estimate: the sum of each internal container's capacity times its
 * element size (hash indices counted at bucket granularity, allocator overhead
 * ignored); adjacency and property storage included. For capacity planning,
 * not accounting. */
GRAPH_LITE_API
graph_lite_status graph_lite_graph_memory_usage(const graph_lite_graph* graph, uint64_t* out_bytes);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* GRAPH_LITE_CORE_H */
