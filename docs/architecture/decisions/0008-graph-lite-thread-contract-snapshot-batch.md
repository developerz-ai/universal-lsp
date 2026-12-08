# 0008 — graph-lite thread contract: read-only snapshots, off-graph batches, thread-safe reservation

**Status:** Accepted
**Date:** 2026-12-07

## Context

- Today the store is single-writer with no thread safety at all
  (`graph-lite/src/store.hpp:17-18`); "many-reader" in
  [graph-lite README](../../graph-lite/README.md) §Concurrency is a promise without an
  entry point.
- Spec §5.2 asks for a concurrency model designed with multi-writer in mind
  (`docs/spec.md:63`). The consumer runs N query threads while one indexer
  replaces per-file subgraphs, and a compaction must not stall either.
- [0004](0004-graph-lite-c-abi.md) forbids callbacks on hot paths, struct layouts
  and C++ types in the header. Status codes are append-only
  (`graph-lite/src/version.cpp:25-32`).
- `graph-lite/include/graph-lite.h` is at 499/500 lines.

## Decision

| Entry point                                                                       | Thread contract                                                                                                                                                                       |
| --------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `graph_lite_snapshot(const g*, g** out_ro)`                                       | Returns a **read-only graph handle**. Every read entry point accepts it; writes return new `GRAPH_LITE_ERR_READ_ONLY`. Any number of threads. Released by `graph_lite_graph_destroy`. |
| `graph_lite_reserve_node_ids` / `graph_lite_reserve_edge_ids`                     | Any thread (atomic `fetch_add`). Reserved-but-unused ids never become live and are never reissued.                                                                                    |
| `graph_lite_batch_create/destroy`, `batch_add_*`, `batch_remove_*`, `batch_set_*` | Built on any thread, never touching the graph.                                                                                                                                        |
| `graph_lite_batch_apply(g, b)`                                                    | All-or-nothing. Single writer; the caller serializes applies.                                                                                                                         |
| `graph_lite_compaction_debt`, `graph_lite_compact`                                | Called on the embedder's thread; safe against the one writer. The library never spawns a thread.                                                                                      |

- Snapshot = immutable base ([0006](0006-graph-lite-csr-base-delta-overlay.md)) + a
  frozen delta, held by refcount. Readers acquire once per call, not per edge.
- New status codes are appended after `GRAPH_LITE_ERR_UNSUPPORTED` (10); never
  renumbered.
- Header split, pure move first: `graph-lite.h` becomes an umbrella over
  `graph-lite/{core,props,walk,persist,batch,algo}.h`. **Embedders include only
  `graph-lite.h`**; sub-headers are an implementation detail of the umbrella.
- Minor version bump of graph-lite (0.1.0 → 0.2.0) when this lands.

## Consequences

- Readers never block on the writer or on compaction; snapshot results are stable
  for the snapshot's lifetime (TSan suite asserts it).
- One writer remains the rule. Multi-writer is reached by building batches in
  parallel and applying serially — the concurrency a per-file indexer needs,
  without lock-free multi-writer storage.
- A snapshot pins memory until released; embedders must not hold one across an
  idle period. `compaction_debt` exposes the cost.
- Bindings get thread safety from the handle type alone; no callback, no lock
  object crosses the ABI.

## Alternatives rejected

- **Internal reader/writer lock around every call.** Readers stall behind compaction
  and every edge visit pays an atomic; GC'd runtimes deadlock when a lock is held
  across a safepoint.
- **True concurrent multi-writer storage now.** Large design cost with no consumer
  needing it: per-file batches built in parallel cover the indexer.
- **Separate snapshot handle type with its own read API.** Doubles every read entry
  point in the ABI; a read-only graph handle reuses them.
- **Library-managed compaction thread.** See [0006](0006-graph-lite-csr-base-delta-overlay.md);
  embedders must own their threads.
- **Many public headers embedders include individually.** Breaks spec §5.1
  single-header ergonomics and every binding's include line.

## Implementation notes (0.2.0)

Where the shipped code refines the sketch above:

- **Snapshot sharing.** The read-only handle IS the frozen state (its own store
  and property copy, sharing the immutable base by `shared_ptr`), reference-counted
  in the handle so persistence and every read entry point work on it unchanged.
  Snapshots are made under the graph's internal writer mutex, and calls with no
  write in between return the same handle; readers on a snapshot take nothing at
  all, which is stronger than "acquired once per call".
- **Compaction hand-over.** `graph_lite_compact` builds off-lock and deposits the
  result; the writer's next write installs it, rebasing what was written since.
  Installing on the compactor's thread would race the writer's own lock-free reads
  of the writable handle.
- **Reservation** advances a counter under the same mutex rather than a bare
  `fetch_add`: the store's own counter is the writer's, and the mutex is already
  the one seam other threads synchronize on.
- **Late ids.** Batches built in parallel apply in any order, so an id reserved
  earlier may be slotted after higher ones. The rank bitmap stays append-only; late
  ids go to a side map and ascending listings sort until the next compaction
  ([0006](0006-graph-lite-csr-base-delta-overlay.md) storage stays otherwise as
  decided).
- `graph_lite_batch_apply` takes an optional `error_op` out-parameter naming the
  refused operation, and `graph_lite_batch_size` reports a batch's length.
