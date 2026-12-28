/*
 * graph-lite/persist.h — saving and loading a graph file.
 *
 * Part of the graph-lite C ABI. Embedders include graph-lite.h, never this
 * file directly: the umbrella is the single supported include
 * (docs/architecture/decisions/0008-graph-lite-thread-contract-snapshot-batch.md).
 */
#ifndef GRAPH_LITE_PERSIST_H
#define GRAPH_LITE_PERSIST_H

#include "core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------ *
 * Persistence (additive)
 *
 * A save writes a complete file in the current format (v2,
 * docs/graph-lite/persistence.md) beside the destination and replaces it with
 * one rename on POSIX. Windows creates absent names only and refuses existing
 * destinations, including concurrent creations. A load verifies the format
 * version and every checksum before publishing any graph state; on POSIX the
 * loaded graph reads its base arrays straight from a read-only mapping of a
 * file the caller owns and nobody else may write (any other file is copied).
 * Such a file must not be modified in place or truncated from the start of
 * the load until the graph AND every snapshot taken from it are destroyed
 * (they share the mapping); replace it by rename instead, as
 * graph_lite_save does.
 * `error_offset` is optional; on failure it receives the byte offset that
 * failed validation, on success the total file size.
 * ------------------------------------------------------------------------ */

/* The on-disk format version this binary writes and accepts. */
GRAPH_LITE_API
uint16_t graph_lite_format_version(void);

/* Creates or replaces `path` with `g`. Returns OK on success,
 * INVALID_ARGUMENT for a null graph or a null or empty path, IO for a filesystem failure
 * (including every existing destination on Windows), or OUT_OF_MEMORY. Basenames accept
 * ASCII letters, digits, '.', '_' and '-' only. After removing punctuation and folding
 * ASCII case, names starting with 'graphlite' or with 'g' and seven hex digits return IO. */
GRAPH_LITE_API
graph_lite_status graph_lite_save(const graph_lite_graph* g, const char* path,
                                  uint64_t* error_offset);

/* Opens the file at `path` into a NEW graph. `path` and `out` are required;
 * `*out` is set only on success and stays null on failure. Any other format
 * version — newer, or an older v1 file, which is not migrated — is
 * VERSION_MISMATCH; a bad or missing checksum, bad header or truncated file is
 * CORRUPT; a file the system does not open, or says it cannot give back whole, is
 * IO, which says nothing about what it holds. Where it does not say so before a
 * page is read, the read is a signal (docs/graph-lite/persistence.md). The caller
 * owns the graph and releases it with graph_lite_graph_destroy. */
GRAPH_LITE_API
graph_lite_status graph_lite_load(const char* path, graph_lite_graph** out, uint64_t* error_offset);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* GRAPH_LITE_PERSIST_H */
