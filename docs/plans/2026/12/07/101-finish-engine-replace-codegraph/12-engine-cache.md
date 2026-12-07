# 12 — Engine index persistence, warm start, Merkle reconcile

> Part of [overview.md](overview.md). Depends on: 03, 08, 09, 11, 01 (ADR 0014). Blocks: 14, 16, 26.
> Owner agent: `engine-dev`. Area: `engine/src/cache/`, `tests/engine/cache/`.

## Why

dz pain: `init` 598 s / 1.2 GB on 19k files; `sync` 4.8 s no-op; mount 6.1 s; index
copied with `VACUUM INTO` per review (`developerz.ai apps/runner/src/harness/code-index.ts:24-31`).
Targets: warm restart → first answer ≤ 250 ms at 1M LOC; no-op sync ≤ 200 ms.

## Files

| File                              | Job                                                                                                                                                                                           |
| --------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `cache/location.{hpp,cpp}`        | `$XDG_CACHE_HOME/ulsp/<xxh3(realpath root)>/` (Windows `%LOCALAPPDATA%`), 0700, owner check. Optional in-repo marker dir per ADR 0014 for dz's "usable index" stat.                           |
| `cache/ulix.{hpp,cpp}`            | Engine container: same section-table _principles_ as graph-lite v2, **separate code** (boundary): file table, symbol SoA, postings, interner, FileFacts, key→node-id map, Merkle tree.        |
| `cache/merkle.{hpp,cpp}`          | Directory Merkle tree of content hashes (Cursor idea): reconcile by walking only subtrees whose stat-hash differs; also cheap `diff(indexA, indexB)` for worktree overlays and review-at-sha. |
| `cache/checkpoint.{hpp,cpp}`      | Atomic replace after settle, every 5 min if dirty, on eviction. No WAL — the source tree is the log.                                                                                          |
| `cache/invalidate.{hpp,cpp}`      | Header records extraction version + per-language `(plugin hash, grammar version)`; mismatch re-extracts only that language. Engine upgrade never needs manual `index` (codegraph pain).       |
| `cache/snapshot_export.{hpp,cpp}` | `ulsp index snapshot <dir>` — consistent copy under a live writer (replaces dz's `VACUUM INTO`); hardlink/reflink when same filesystem.                                                       |
| `cache/overlay.{hpp,cpp}`         | Glean-style stacked index: immutable base (commit) + overlay (dirty files / worktree / branch) hiding and replacing per-file facts. Readers see the merged view.                              |

Warm start: mmap → eager checksum → parallel stat walk → serve; stale files reconcile
in background, answers carry `pending_files` until settled.

## Tests

- Crash at every checkpoint step ⇒ previous checkpoint loads (reuse failure-injection pattern).
- Corrupt cache ⇒ discarded with a logged reason + full rebuild, never a wrong answer.
- Version bump of one plugin ⇒ only its files re-extracted (counter).
- Overlay: base at sha A, overlay edits ⇒ answers equal a fresh index of the edited tree.
- Snapshot under concurrent writes ⇒ loadable, consistent epoch.

## Done when

- Warm-start and no-op sync targets met on the corpus (23).
