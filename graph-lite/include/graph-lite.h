/*
 * graph-lite — a small, dependency-free, embeddable property-graph library.
 *
 * THIS HEADER IS THE CONTRACT. It is C, with C linkage, and it is what every
 * embedder binds against: C, C++, Ruby (FFI), JavaScript (N-API / bun:ffi),
 * Python (ctypes / cffi), Rust, Go, and anything else with an FFI. C++ callers
 * who want ergonomics use graph-lite.hpp, which is header-only, implemented
 * entirely in terms of this file, and exports nothing of its own.
 *
 * C++ has no stable ABI across compilers or standard-library versions, so a C++
 * signature here would be unlinkable from another toolchain and unusable from
 * any non-C++ runtime. See docs/architecture/decisions/0004-graph-lite-c-abi.md.
 *
 * ABI RULES
 *   - No C++ type ever crosses this boundary.
 *   - Handles are opaque. Struct layout in a public header is an ABI promise.
 *   - Failures are integer codes, distinct per reason a caller must distinguish.
 *   - Buffers are caller-owned with an explicit size, or paired with an explicit
 *     free function — an embedder cannot free what a different allocator made.
 *   - Additive only. Changing an exported entry point breaks every binding
 *     silently, at load time.
 *
 * DATA MODEL (generic on purpose)
 *   Typed nodes and typed, directed edges, both carrying arbitrary key/value
 *   properties. Every domain concept a caller has is a node type or an edge type
 *   that the CALLER defines and names; none of them appear here. Keeping this
 *   header free of any caller's vocabulary is what makes the library reusable and
 *   cheap to extract, and the rule is enforced mechanically rather than by review
 *   discipline — see scripts/lint/graph-lite-vocabulary.ts.
 *
 * STATUS
 *   Model phase (v0.1.0): the in-memory node/edge model with typed
 *   properties ships behind this ABI — create/destroy, add/remove, counts,
 *   adjacency listing and property storage — with stable, never-reused ids and
 *   both adjacency directions materialized contiguously (see benchmark.md).
 *   Native traversal ships over the contiguous forward and reverse adjacency.
 *   Persistence ships: save/load through this ABI, with an explicit format
 *   version and verified checksums — see docs/graph-lite/persistence.md.
 *   v0.2.0 (unreleased) moves to a CSR base + overlay store and persistence
 *   format v2 (mmap load; v1 files are refused, not migrated), and adds
 *   read-only snapshots, id reservation, all-or-nothing batches and
 *   embedder-driven compaction (graph-lite/batch.h), tag-set filters
 *   (graph-lite/walk.h) and whole-graph algorithms (graph-lite/algo.h).
 *
 * Licensed under the MIT License. See graph-lite/LICENSE.
 */
#ifndef GRAPH_LITE_H
#define GRAPH_LITE_H
/* Ids and counts are fixed-width on purpose — their width is ABI, so it comes
 * from <stdint.h> and never from a platform-dependent type. */
#include <stdint.h>

/* x-release-please-start-major */
#define GRAPH_LITE_VERSION_MAJOR 0
/* x-release-please-end */
/* x-release-please-start-minor */
#define GRAPH_LITE_VERSION_MINOR 2
/* x-release-please-end */
/* x-release-please-start-patch */
#define GRAPH_LITE_VERSION_PATCH 1
/* x-release-please-end */
#define GRAPH_LITE_VERSION_STRING "0.2.1" /* x-release-please-version */

/* The ABI, by area. This is the only header an embedder includes. */
#include "graph-lite/algo.h"
#include "graph-lite/batch.h"
#include "graph-lite/core.h"
#include "graph-lite/persist.h"
#include "graph-lite/props.h"
#include "graph-lite/walk.h"

#endif /* GRAPH_LITE_H */
