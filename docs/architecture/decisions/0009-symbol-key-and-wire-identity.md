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
  - `kind` is one of a closed list, the same idea in every language
    ([0025](0025-one-closed-vocabulary-of-kinds.md)).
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
  **handle** (`#` + the first hex digits of the key hash: 6, or as many more as no
  other symbol of the index shares). Every tool accepts a handle where it accepts a name.
  - One function makes it (`indexer::symbol_handle`), for MCP, the CLI, the hook, the
    exports and `ulsp/explore`. Six digits alone are not enough: some pair of symbols
    shares them from about 5,000 symbols on, and 300 pairs do in 100,000 (counted,
    2026-12-22). Until that day every place printed six digits, and a question about one
    symbol of a pair was answered for the other.
  - A handle printed once stays good for as long as the symbol exists: any longer
    beginning of the hash names the symbol too, whether or not it is still needed.
  - **A clash that comes later is said, never resolved.** When a new symbol comes to share
    the digits of a handle already printed, that handle names both: a question about one
    symbol answers with the two and their longer handles, and nothing is written.
  - What is left: the handle of a symbol that is gone names nothing, unless a symbol made
    since begins with the same six digits, 1 chance in 16.7 million for each. The write
    tools therefore name the target, its path and its line in every preview.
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
