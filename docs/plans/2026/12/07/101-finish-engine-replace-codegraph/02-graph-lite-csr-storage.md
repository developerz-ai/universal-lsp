# 02 — graph-lite: CSR base + delta overlay

> Part of [overview.md](overview.md). Depends on: 01 (ADR 0006). Blocks: 03, 04, 05.
> Owner agent: `graph-lite-dev`. Area: `graph-lite/src/`, `tests/graph-lite/`.

**Vocabulary ban applies.** In `graph-lite/**`, `tests/graph-lite/**`,
`docs/graph-lite/**` the executor may **not** write: `lsp, symbol, hover,
completion, diagnostic, document, workspace, plugin, lua, treesitter`, nor
"language server", "tree sitter", "call graph", "import graph", "goto definition",
"universal lsp" (`scripts/lint/graph-lite-vocabulary.ts:49-69`). Say node, edge,
tag, segment, overlay, snapshot.

## Why

Spec §5.2 (`docs/spec.md:60`) promises CSR; the store is dense vectors +
`unordered_map` id→slot + doubling run pools (`graph-lite/src/store.hpp:1-17,133-232`).
Baseline 623 B/node, 166 B/edge (`docs/graph-lite/benchmark.md`). Target ≤ 32 B/node,
≤ 48 B/edge both directions, excluding properties.

## Files

- `graph-lite/src/store.hpp`, `store.cpp` (499 lines — **split first**, pure move, green before/after).
- New: `src/base_segment.{hpp,cpp}` (immutable CSR), `src/delta.{hpp,cpp}`,
  `src/id_rank.{hpp,cpp}` (rank bitmap), `src/intern.{hpp,cpp}` (tags, keys, string pool),
  `src/columns.{hpp,cpp}` (columnar properties), `src/u64_map.hpp` (private open addressing).
- `src/model.cpp`, `src/cursor.cpp`, `src/traversal.cpp` — read through a merged view.
- `graph-lite/bench/store_bench.cpp` — add footprint counters.
- `docs/graph-lite/README.md:64` ("dense-record layout") and `data-model.md`.

## Design (from ADR 0006)

| Part       | Structure                                                                                                                                                                                 |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Base       | Nodes sorted by id; dense index = position. `out_off[N+1]`, `in_off[N+1]` u64; per direction SoA `nbr[] u32`, `etag[] u32`, `eidx[] u32`. Built by counting sort (2 passes + prefix sum). |
| Delta      | New nodes get dense indices after base; added edges in per-node small vectors keyed by dense index; removals as tombstone bitsets over base indices.                                      |
| Merge read | base slice minus tombstones, then delta list. Monotonic ids ⇒ order contract holds without sorting.                                                                                       |
| id→dense   | Base: rank bitmap, 1024-id blocks (128 B bits + u32 prefix rank), popcount lookup. Delta: `u64→u32` open addressing.                                                                      |
| Interning  | Node/edge tags → dense u32 per segment; property keys → key ids; strings → dedup pool with u64 offsets.                                                                                   |
| Properties | Columnar per (owner kind, key); dense array + presence bitmap if density ≥ 1/8 else sorted `(dense, value)`.                                                                              |
| Tag index  | Per-tag posting list (CSR keyed by tag code) + delta lists.                                                                                                                               |
| Compaction | Internal function here; ABI exposure in 04.                                                                                                                                               |

C++ rules for this slice: no `std::unordered_map` on hot paths; all arrays
`std::vector` with explicit `reserve` from counts; `std::span` views; `[[nodiscard]]`
on every builder; `static_assert` on SoA element sizes; `noexcept` on read paths;
no exceptions cross the C seam (existing `guarded()` wrapper).

## Tests (TDD — red first)

- Shadow-model churn test (`tests/graph-lite/store_test.cpp`, 491 lines — add a new
  `store_csr_test.cpp` instead): random add/remove/compact sequences vs a naive model,
  fixed seeds, assert identical cursors/traversals after every op.
- Order contract: edge ids ascend per node list across base+delta.
- Rank bitmap: boundary ids (block edges, id 0 invalid, sparse/dense).
- Alloc-failure test pattern from `tests/graph-lite/alloc_failure_test.cpp` for each new builder.
- Footprint test: B/node and B/edge under a fixed seed asserted ≤ target (hard).
- Register via `ulsp_add_test` (`tests/CMakeLists.txt:10-20`), prefix `graph_lite_`.

## Done when

- `bin/dev test graph_lite_` green under `dev` and `asan`; standalone build green.
- Footprint test passes targets; `graph_lite_bench` bulk insert ≥ 10× baseline.
- No public header change in this slice (ABI unchanged; 04 adds entry points).
