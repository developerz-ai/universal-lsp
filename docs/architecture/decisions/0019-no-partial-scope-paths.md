# 0019 — Resolution stays eager and name-tracked; stack-graphs partial paths are not built

**Status:** Proposed
**Date:** 2026-12-14

## Context

- [Slice 10](../../plans/2026/12/07/101-finish-engine-replace-codegraph/10-resolution-graph.md)
  planned a P2: `resolve/partial_paths.{hpp,cpp}`, "stack-graphs-style file-local
  partial scope paths … stitched at resolve time; TS/JS and Python first". It was
  never started and stood as an open item on the slice.
- What stack graphs deliver, and what already delivers it here
  ([research §3](../../research/2026-12-competitive-techniques.md), sources read
  2026-12-14):

  | Stack graphs                                                 | Here                                                                                                                         |
  | ------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------- |
  | File-incremental analysis, each file's subgraph in isolation | FileFacts per file, cached by content hash; a resolution records the names it consulted and only their readers resolve again |
  | No build step, no configuration                              | Build files read as data, never a compiler                                                                                   |
  | Cheap queries: per-file partial paths stitched at query time | Edges are resolved at settle and materialized; a query is a graph read, with no path search to shorten                       |
  | Bounded search: cycle and similar-path detection             | 32 candidates per reference ([0010](0010-uncertain-resolution-candidate-edges.md)), re-export chains ≤ 8, alias chains ≤ 16  |

- The one thing partial paths would add is a member lookup through a scope that
  another file exports, with no receiver type. No measurement says this shape is
  where references are lost. The open items on slice 10 are C++ macros and
  overloads; the two "ours wrong" classes found by differential triage were
  receiver-blind member calls and namespace-blind C++ type references. None is a
  name-binding problem a syntactic scope graph encodes.
- TypeScript and Python, the planned first targets, measure 0.997 certain-edge
  precision (`tests/corpus/scip/baseline.json`, 2026-12-13).
- [github/stack-graphs](https://github.com/github/stack-graphs) was "archived by
  the owner on Sep 9, 2025". Its per-language graph-construction rules were the
  part that did not scale to contributors
  ([plan research](../../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)).
- `bin/qa scip` reports precision and recall, not _why_ a reference was missed.

## Decision

- **P2 is not built.** No `resolve/partial_paths`, no scope-graph engine, no
  path stitching at resolve or query time.
- Cross-file resolution has one path: the lookup order of slice 10 over
  per-file facts, with consulted-name invalidation and candidate edges.
- **Reopen only on this evidence:** `bin/qa scip` gains a miss taxonomy (each
  missed reference bucketed by syntactic shape, in `scripts/qa/scip-edges.ts`),
  and the bucket "member access through a re-exported or returned scope, no
  receiver type available" holds **≥ 20% of the misses of one deep language**.
  A reopening ADR names that number and the corpus it came from.

## Consequences

- This removes P2 from slice 10's scope and nothing else. Every other "Done
  when" line of the slice still has to hold before it closes: P1 and P1.5 for
  the deep languages, certain-edge precision ≥ 0.95 with recall reported per
  language, and a single-file edit re-resolving only its dependents.
- A reference of the shape above stays a candidate edge or unresolved: unknown,
  not wrong.
- The miss taxonomy is not built by this ADR. Until it exists the trigger
  cannot fire, and nobody can claim P2 would move a number. Building it is
  cheap and is the precondition for any future resolution design, not only this
  one.
- Receiver precision improves through Tier 3 types
  ([slice 20](../../plans/2026/12/07/101-finish-engine-replace-codegraph/20-tier3-types.md)),
  not through a second name-binding model.

## Alternatives rejected

- **Build P2 as planned, TS/JS and Python first.** Those two are already at
  0.997. It would be a second resolution path beside `resolve/lookup.cpp`, and
  this repo ships one path, replaced completely.
- **Replace the lookup with a scope-graph engine.** Discards the C++ lookup
  (standard lookup order, overload arity, argument-dependent lookup), which has
  no scope-graph equivalent, and adopts the rule language that sank the
  original.
- **Leave it "not started".** An open item with no owner and no trigger blocks
  "every slice complete" and is proposed again by the next agent to read the
  plan.
- **Precompute per-file paths only as a query-time cache.** There is no
  query-time resolution to cache; relations answer in single-digit
  milliseconds from materialized edges.
