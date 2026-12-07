/*
 * graph-lite/props.h — typed key/value properties on nodes and edges.
 *
 * Part of the graph-lite C ABI. Embedders include graph-lite.h, never this
 * file directly: the umbrella is the single supported include
 * (docs/architecture/decisions/0008-graph-lite-thread-contract-snapshot-batch.md).
 */
#ifndef GRAPH_LITE_PROPS_H
#define GRAPH_LITE_PROPS_H

#include "core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------ *
 * Properties
 *
 * Owned by a node or an edge: (kind, id). Keys are NUL-terminated strings; any
 * non-NULL string is a key, the empty string included. Setting an existing key
 * overwrites it and may change its value kind. Removing a node or edge removes
 * its properties.
 *
 * Errors: NULL pointer arguments or an unknown kind -> INVALID_ARGUMENT; a
 * missing owner or key -> NOT_FOUND; a get_* of the wrong value kind ->
 * INVALID_ARGUMENT.
 * ------------------------------------------------------------------------ */

GRAPH_LITE_API
graph_lite_status graph_lite_set_int(graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                                     const char* key, int64_t value);
GRAPH_LITE_API
graph_lite_status graph_lite_set_double(graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                                        const char* key, double value);
/* Any nonzero value is stored as true. */
GRAPH_LITE_API
graph_lite_status graph_lite_set_bool(graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                                      const char* key, int value);
/* The string is copied. */
GRAPH_LITE_API
graph_lite_status graph_lite_set_string(graph_lite_graph* g, graph_lite_kind kind, graph_lite_id id,
                                        const char* key, const char* value);

GRAPH_LITE_API
graph_lite_status graph_lite_property_kind(const graph_lite_graph* g, graph_lite_kind kind,
                                           graph_lite_id id, const char* key,
                                           graph_lite_value_kind* out);

GRAPH_LITE_API
graph_lite_status graph_lite_get_int(const graph_lite_graph* g, graph_lite_kind kind,
                                     graph_lite_id id, const char* key, int64_t* out);
GRAPH_LITE_API
graph_lite_status graph_lite_get_double(const graph_lite_graph* g, graph_lite_kind kind,
                                        graph_lite_id id, const char* key, double* out);
/* *out is 0 or 1. */
GRAPH_LITE_API
graph_lite_status graph_lite_get_bool(const graph_lite_graph* g, graph_lite_kind kind,
                                      graph_lite_id id, const char* key, int* out);
/* *len is the byte length excluding the NUL, always set on a string property.
 * Success needs cap >= *len + 1 and NUL-terminates buf; otherwise
 * BUFFER_TOO_SMALL. buf may be NULL when cap == 0 (the size query). */
GRAPH_LITE_API
graph_lite_status graph_lite_get_string(const graph_lite_graph* g, graph_lite_kind kind,
                                        graph_lite_id id, const char* key, char* buf, size_t cap,
                                        size_t* len);

GRAPH_LITE_API
graph_lite_status graph_lite_remove_property(graph_lite_graph* g, graph_lite_kind kind,
                                             graph_lite_id id, const char* key);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* GRAPH_LITE_PROPS_H */
