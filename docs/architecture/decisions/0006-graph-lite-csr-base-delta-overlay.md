# 0006 — graph-lite storage is a frozen CSR base plus a delta overlay

**Status:** Accepted
**Date:** 2026-12-07

## Context

- Spec §5.2 promises CSR storage that maps onto a near-zero-parse file
  (`docs/spec.md:58-63`). As of 2026-12-07 the store is dense record vectors, an
  `unordered_map` id→slot, and per-node runs in doubling gap pools: `SlotPool`
  (`graph-lite/src/store.hpp:74-123`), `Store` (`graph-lite/src/store.hpp:126-226`).
- Measured footprint: 623.4 B/node, 166.4 B/edge after churn
  (`docs/graph-lite/benchmark.md:29`). Target: ≤ 32 B/node, ≤ 48 B/edge with both
  directions, properties excluded.
- `graph-lite/src/store.cpp` is at 499/500 lines; the layout cannot grow in place.
- Ids are issued monotonically and never reused (`graph-lite/src/store.hpp:14-15`),
  and neighbour lists promise ascending edge ids
  (`docs/graph-lite/data-model.md:48`).
- The consumer's write pattern is bulk build, then many small per-key replacements;
  reads dominate.

## Decision

| Part        | Shape                                                                                                                                                                              |
| ----------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Base        | Immutable CSR. Nodes sorted by id, dense index = position. `out_off[N+1]`, `in_off[N+1]` (u64); per direction SoA `nbr[] u32`, `etag[] u32`, `eidx[] u32`. Built by counting sort. |
| Delta       | New nodes get dense indices after the base; added edges in per-node small vectors; removals as tombstone bitsets over base indices.                                                |
| Merged read | Base slice minus tombstones, then delta list. Monotonic ids ⇒ ascending order by concatenation, no sort.                                                                           |
| id → dense  | Base: rank bitmap in 1024-id blocks (popcount). Delta: private open-addressing `u64 → u32`.                                                                                        |
| Properties  | Columnar per (owner kind, key); dense + presence bitmap at density ≥ 1/8, sorted pairs below.                                                                                      |
| Compaction  | Folds delta into a new base. **Embedder-called**; the library never spawns a thread. ABI in [0008](0008-graph-lite-thread-contract-snapshot-batch.md).                             |

No public header change: the C ABI ([0004](0004-graph-lite-c-abi.md)) already hides
layout.

## Consequences

- Base arrays are exactly what format v2 maps ([0007](0007-graph-lite-format-v2.md));
  load becomes verify + point spans.
- Reads pay one tombstone test and one extra list per node until compaction;
  `compaction_debt` makes that cost visible to the embedder.
- Writes no longer relocate runs; removal is a tombstone bit, not a swap-remove
  with pool fixups.
- Shadow-model churn tests are mandatory (random add/remove/compact vs a naive
  model, fixed seeds) — two structures now answer every read.

## Alternatives rejected

- **Keep the run/gap pools, tune them.** 623 B/node is structural (hash map +
  record + gap slack), not a tuning problem; it also cannot be mmapped.
- **Mutable CSR with in-place insertion.** O(E) shift per insert; the consumer does
  many small replacements.
- **Library-owned background compaction thread.** Breaks the embedding promise:
  bindings for GC'd runtimes must control every thread that touches their heap.
- **LSM-style multi-level segments.** More read amplification than one base + one
  delta for a workload with one writer and periodic compaction. Revisit only if
  measured.
