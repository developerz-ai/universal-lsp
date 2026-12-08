# 0015 — Lazy, on-demand workspaces and cross-process sharing

**Status:** Accepted
**Date:** 2026-12-07

## Context

- Two or more teams of agents run on one PC against two or more repos at once. Each
  team is several processes: editors and long-lived agents reach the shared daemon
  ([0013](0013-process-modes-daemon-and-runner.md)); dz runners spawn many
  `ulsp serve --mcp --no-daemon` processes, several of them on the same repo.
- codegraph needs an explicit `init` per repo before the first answer, and its
  per-project daemons each index independently ([research](../../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)).
  A first query against a repo nobody indexed must still answer, and quickly.
- The engine cache ([0014](0014-engine-cache-location-and-index-marker.md)) is keyed
  by realpath and replaced atomically: readers never see a torn checkpoint, but
  nothing stops two processes from both writing one.
- A workspace's heap state is large (symbols, facts, graph); a daemon serving
  many repos must bound it without losing the warm cache.

## Decision

**A workspace exists because a request named it.** There is no registration step.

| Seam                 | Rule                                                                                                                                                                                                                                                                                                                                                                                  |
| -------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Naming a root        | MCP `projectPath`, else the session's cwd; LSP `workspaceFolders`/`rootUri`. Canonicalised by `realpath`; the realpath is the workspace's identity in the daemon and the cache.                                                                                                                                                                                                       |
| Registry             | Root → workspace host, one per root per process. Refcounted by sessions; kept for a grace period (default 10 min) after the last one leaves. Each host owns its thread, its background pool and its index — no lock is shared between two workspaces.                                                                                                                                 |
| States               | `cold` (no usable cache) → `indexing` → `warm`; `evicted` (heap dropped, cache on disk) reloads on the next request.                                                                                                                                                                                                                                                                  |
| Demand indexing      | A cold workspace answers before it is fully indexed. The query's files come first: named paths, files whose name or content contains a query token, then their imports transitively to a bounded depth. Those integrate on the host before the answer; the rest integrate in priority-ordered chunks, each preemptible by the next interactive request.                               |
| Completeness         | Every answer's `index:` line counts the files still pending. `settle` waits for zero.                                                                                                                                                                                                                                                                                                 |
| Memory               | One global budget per process (default `min(25 % RAM, 4 GiB)`, `ULSP_MEMORY_BUDGET` overrides). Over budget, the least recently used idle workspace checkpoints and drops its heap; its next request reloads warm from the cache.                                                                                                                                                     |
| Cross-process writes | Per cache directory, one writer, elected by `flock(LOCK_EX \| LOCK_NB)` on `<cache>/writer.lock`, held for the writer's lifetime. Every other process on that root is a reader: it loads the checkpoint, integrates disk changes in memory, never writes, and reloads when the checkpoint's identity changes. A reader retries the lock and takes over writing when the writer exits. |
| Federation           | Across workspaces of one process, by package name: a workspace exports `name → root` from its manifest (`package.json`, `go.mod`, `Cargo.toml`, `pyproject.toml`); an import whose spec starts with another workspace's package name is a moniker `(workspace, name)`. A federated query walks each workspace's own graph and joins on monikers. There is no merged graph.            |

The same registry runs in both process modes: the daemon serves many sessions on
many roots; a runner serves one session, usually on one root. The writer election
is what keeps both modes, and a draining old daemon beside its replacement, from
writing one cache twice.

## Consequences

- No `init` is required to ask a question; `init` remains the way to build the full
  index ahead of time and to write the dz marker.
- The first answer on a cold repo is partial by design and says so; agents that need
  a complete view call `settle`.
- Answers in a reader process can lag the writer's checkpoint, never the disk: a
  reader integrates changes itself, it only does not persist them.
- An evicted workspace costs its cache on disk and a reload of milliseconds.
- A version-mismatch respawn needs no special cache handling: the old daemon holds
  the writer locks until it exits, the new one reads until then.

## Alternatives rejected

- **Explicit registration (`ulsp init` before any query).** codegraph's model; the
  first query on a fresh checkout fails, and agents do not run setup steps.
- **Index the whole repo before the first answer.** Minutes on a large repo, for a
  question about three files.
- **One lock per checkpoint write only (the status quo).** Two processes still both
  index and both write; work is duplicated and the later write silently wins.
- **A coordinator process for runners.** It is a daemon by another name, which runner
  mode exists to avoid ([0013](0013-process-modes-daemon-and-runner.md)).
- **A merged multi-repo graph.** Unbounded memory, and one repo's change invalidates
  all of it.
- **Per-workspace memory caps.** A small repo's unused headroom cannot help a large
  one; a global budget with LRU can.
