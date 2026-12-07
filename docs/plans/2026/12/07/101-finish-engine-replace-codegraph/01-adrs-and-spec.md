# 01 — ADRs and spec amendments

> Part of [overview.md](overview.md). Depends on: nothing. Blocks: every other slice.
> Owner agent: `architect` → `docs-dev`. Area: `docs/`.

Every one-way door this plan opens gets an ADR **before** the code that walks
through it. Spec is amended by ADR, never edited into disagreement
(`docs/spec.md:3-6`).

## Files

- `docs/architecture/decisions/0005-…` through `0014-…` (new; numbering per ADR 0001).
- `docs/architecture/decisions/README.md` — index rows.
- `docs/spec.md` — only the pointer lines each ADR names (§2, §5.2, §6.2, §12, §13, §14).
- `CLAUDE.md` status line `CLAUDE.md:7` and `graph-lite` version drift (header says
  0.1.0 at `graph-lite/include/graph-lite.h:48-51`, docs say 0.0.1-wip).

## ADRs to write

| #    | Title                                                   | Decision (short)                                                                                                                                                                                                                          | Unblocks   |
| ---- | ------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------- |
| 0005 | Language tiers: 11 deep + breadth at "Tier 1 + tags"    | Spec §12 eleven stay at T1–T4; ~30 more ship declared **T1+tags** (defs/refs from `tags.scm`, P1 resolution only). Level is reported per language in `status`.                                                                            | 18, 19     |
| 0006 | graph-lite storage: frozen CSR base + delta overlay     | Replaces the run/gap `SlotPool` (`graph-lite/src/store.hpp:133-232`). Monotonic ids keep "ids ascend per list" by concatenation. Compaction is embedder-called; library never spawns threads.                                             | 02         |
| 0007 | graph-lite format v2 replaces v1                        | Section table, LE-only, 64 B / 4 KiB alignment, xxh3-64 per section + per 64 KiB block, eager verify, mmap load; v1 refused with `VERSION_MISMATCH` (pre-release, one path). Drops the 256 MiB cap (`graph-lite/src/persistence.hpp:24`). | 03         |
| 0008 | graph-lite thread contract + snapshot/batch/reserve ABI | Read-only snapshot = read-only graph handle; `reserve_*` thread-safe; batches built off-graph, applied serially; new status codes appended.                                                                                               | 04, 07     |
| 0009 | Symbol key + wire identity                              | Key = `path-id ⟂ qualified-name ⟂ kind ⟂ sibling-ordinal`, **no range**. MCP/CLI never expose graph ids.                                                                                                                                  | 10, 11, 13 |
| 0010 | Uncertain resolution = `*_candidate` edges              | Never a certain edge from a guess; queries default to certain, report uncertain count.                                                                                                                                                    | 10         |
| 0011 | Vendored dependency set + license allowlist             | tree-sitter, grammars, xxHash, yyjson, ankerl::unordered_dense, Lua 5.4, standalone Asio, mimalloc (daemon only), google-benchmark. Each pinned by commit in one manifest; guard enforces license + pin.                                  | 06         |
| 0012 | Agent surface: MCP tools + codegraph compatibility      | Tool set and the `codegraph_explore` text format kept byte-compatible (see 13); errors are real errors on missing index (dz contract #8).                                                                                                 | 13, 14, 26 |
| 0013 | Process modes: shared daemon vs `--no-daemon`           | Editor/agent shim → per-user daemon; runner mode = in-process, exits on stdin EOF / parent death, zero egress, no `$HOME` registry.                                                                                                       | 16         |
| 0014 | Engine cache location + index-dir contract              | Cache in `$XDG_CACHE_HOME/ulsp/<xxh3(realpath)>/`; optional in-repo marker dir for dz (`.ulsp/` or `.codegraph/` compat, decided here). Cache is not a door; marker path is.                                                              | 12, 26     |

Deferred ADR (write only when picked up): native git reading (libgit2 vs own pack
reader) for co-change/blame — see 21.

## Spec amendments carried by the ADRs

- §12 languages → pointer to 0005 + the matrix in [19-languages-breadth.md](19-languages-breadth.md).
- §13 NFRs → numeric targets table from [23-perf-benchmarks.md](23-perf-benchmarks.md).
- §6.2 MCP → tool list pointer to 0012.
- §14 phases → pointer to this plan's milestone map (overview).
- New §: "Replacing codegraph for agents" — goal, compatibility contract, non-goals
  (no SQLite source of truth; spec §2 debug store **not built**).

## Doc staleness to fix in the same PR

| Stale claim                                                     | Where                                                   |
| --------------------------------------------------------------- | ------------------------------------------------------- |
| "Traversal, persistence and properties remain design"           | `README.md:42-44`                                       |
| persistence "remains design"                                    | `docs/graph-lite/data-model.md:4-7`                     |
| suite list missing persistence suites                           | `docs/graph-lite/standalone-isolation.md`               |
| cites nonexistent `docs/architecture/non-functional.md`         | `cmake/Dependencies.cmake` comment                      |
| boundary guard names nonexistent preset `graph-lite-standalone` | `scripts/lint/graph-lite-boundary.ts` message           |
| CHANGELOG has no entries for PRs #22–#52                        | `CHANGELOG.md:32`                                       |
| one-PR-per-slice wording vs cadence                             | `CLAUDE.md:218` vs `docs/standards/pr-cadence.md:46-48` |

## Tests

- `bun run scripts/lint/index.ts` (doc-links resolves every new ADR link).

## Done when

- Ten ADRs merged with status `Accepted`; spec points at each; no stale claim above
  survives `grep`.
