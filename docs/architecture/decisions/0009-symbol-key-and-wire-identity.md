# 0009 — Symbol key has no range; graph ids never leave the process

**Status:** Accepted
**Date:** 2026-12-07

## Context

- codegraph ids are `kind:sha256(path:kind:name:line)`: a line shift above a symbol
  re-ids it and churns every edge touching it
  ([research](../../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)).
  Agents editing files on disk shift lines constantly — the default case here.
- graph-lite ids are stable and never reused, but they are per-graph: a rebuilt
  cache, a worktree overlay or another workspace issues different ids for the same
  symbol.
- Agents loop on name collisions (`run`, `handle`, `index`); a short reusable
  handle stops the loop.
- The materializer diffs old vs new per-file facts and must keep a node id for every
  symbol whose identity did not change.

## Decision

- **Symbol key** = `path-id ⟂ qualified-name ⟂ kind ⟂ sibling-ordinal`.
  - `sibling-ordinal` disambiguates same-name, same-kind siblings (overloads,
    redeclarations) by declaration order within the parent.
  - **No range, no line, no byte offset** in the key.
- Materialization keeps the graph-lite node id for every unchanged key; only
  changed keys get new ids.
  - One exception (2026-12-13): a node's kind can be settled after its key. In C++,
    `void ns::f() {}` is a method until a file shows that `ns` is a namespace.
    graph-lite fixes a node's kind at creation, so the corrected node is a new one
    with a new id. The key, and the handle made from it, stay as they were, and
    the edges of both ends are written again in the same settle.
- **Wire identity**: MCP and CLI expose `path:line`, qualified names and a short
  **handle** (`#` + 6 hex, derived from the key hash, lengthened on collision).
  Every tool accepts a handle where it accepts a name.
- **graph-lite ids never appear on the wire.** They are an in-process detail.
- Cross-workspace references use SCIP-style moniker strings built from the key,
  never ids.

## Consequences

- Moving a function 40 lines keeps its key, node id and handle (golden test in
  `extract/symbol_key`).
- Renaming a symbol, or reordering same-name overloads, changes identity — correct:
  that is a different symbol to every caller.
- Handles survive cache rebuilds and restarts because they derive from the key, not
  from storage.
- The key format is a one-way door once handles are persisted by agents or dz.

## Alternatives rejected

- **Range in the key (codegraph).** Every edit above a symbol churns ids and edges;
  incremental updates become full re-resolution.
- **Expose graph-lite ids as handles.** Not stable across rebuilds, overlays or
  workspaces; an agent holding one gets a different symbol after a cache rebuild.
- **Content hash of the symbol body.** Every body edit re-ids the symbol; callers'
  edges churn on the edit that matters most.
- **Qualified name alone.** Overloads and redeclarations collide; same-named
  file-local symbols in different files collide without the path.
