# 04 — graph-lite: snapshots, batches, reservation, compaction (ABI)

> Part of [overview.md](overview.md). Depends on: 01 (ADR 0008), 02. Blocks: 07, 10.
> Owner agent: `graph-lite-dev`. Area: `graph-lite/include/`, `graph-lite/src/`, `scripts/lint/graph-lite-exports.ts`, `tests/graph-lite/`.

**Vocabulary ban applies** (see [02](02-graph-lite-csr-storage.md)).

## Header split first

`graph-lite/include/graph-lite.h` is at 499/500 lines. Split, pure move, before
adding anything: `graph-lite.h` (umbrella, includes the rest) + `graph-lite/core.h`,
`graph-lite/props.h`, `graph-lite/walk.h`, `graph-lite/persist.h`,
`graph-lite/batch.h`, `graph-lite/algo.h`. C-compiled test
(`tests/graph-lite/c_abi_test.c`) and binding probes (`bindings/*/reference.*`)
must keep working unchanged. Update `graph-lite/CMakeLists.txt` install rules.
Embedders still include **one** header (spec §5.1 single-header ergonomics); record
"umbrella + sub-headers, embedders include only `graph-lite.h`" in ADR 0008. A
release step (24) may also emit an amalgamated `graph-lite.h` + `graph-lite.c`
for SQLite-style drop-in vendoring.

## New entry points (additive; each added to the allowlist in `scripts/lint/graph-lite-exports.ts`)

| Entry point                                                                               | Contract                                                                                                                                                                                                                                          |
| ----------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `graph_lite_snapshot(const g*, g** out_ro)`                                               | Read-only graph handle; every read entry point accepts it; writes return new `GRAPH_LITE_ERR_READ_ONLY`; released by `graph_lite_graph_destroy`. Internally `std::atomic<std::shared_ptr<const Snapshot>>`; acquired once per call, not per edge. |
| `graph_lite_reserve_node_ids(g, n, *first)` / `_edge_ids`                                 | `fetch_add` on counters; thread-safe; unused reserved ids never become live.                                                                                                                                                                      |
| `graph_lite_batch_create/destroy`, `batch_add_node/edge`, `batch_remove_*`, `batch_set_*` | Built on any thread without touching `g`.                                                                                                                                                                                                         |
| `graph_lite_batch_apply(g, b)`                                                            | All-or-nothing; serialized; empty graph or batch > base ⇒ counting-sort bulk build into new base.                                                                                                                                                 |
| `graph_lite_compaction_debt(g, *ratio)`, `graph_lite_compact(g)`                          | Embedder calls on its own thread; builds base′ off-lock from snapshot, short mutex to rebase ops logged since; library never spawns threads.                                                                                                      |

Status codes appended only (never renumber, `graph-lite.h` enum with `_FORCE_INT`).
No callbacks, no struct layouts in the header (ADR 0004).

`graph-lite.hpp`: RAII `Snapshot`, `Batch`, move-only, `[[nodiscard]]`; plus the
missing cursor wrapper and degree helpers noted in the survey.

## Thread contract (document in `docs/graph-lite/README.md`)

Read-only handles: any number of threads. `reserve_*`: any thread. `compact`: safe
against the one writer. Everything else: single writer, caller serializes.

## Tests

- TSan suite `graph_lite_concurrency_test` (needs the `tsan` preset from 07): N readers
  walking snapshots while a writer applies batches and a third thread compacts; readers
  assert snapshot-stable results (counts and walk output unchanged during their life).
- Batch atomicity: injected alloc failure mid-apply ⇒ graph unchanged.
- Bulk build equivalence: batch-applied graph == op-by-op graph (cursor-for-cursor).
- C ABI test extended in C (`c_abi_test.c`), binding probes extended for snapshot + batch.

## Done when

- Exports guard green with the new names; C test compiles as C.
- Bulk build ≥ 20M edges/s/thread on the bench; TSan suite clean.
- graph-lite minor version bumped (CMake + header macros + test libs hardcoding 0.1.0
  in `tests/graph-lite/CMakeLists.txt`).
