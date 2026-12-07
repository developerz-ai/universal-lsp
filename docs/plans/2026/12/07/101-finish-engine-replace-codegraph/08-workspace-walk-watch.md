# 08 — Workspace: walk, ignore, hash, watch, debounce, settle

> Part of [overview.md](overview.md). Depends on: 07. Blocks: 09, 12, 13, 16.
> Owner agent: `engine-dev`. Area: `engine/src/workspace/`, `engine/src/watch/`, `tests/engine/workspace/`.
> Read first: `docs/engine/filesystem-changes.md`, `docs/research/things-to-know.md` (debounce numbers).

## Why

Agents edit on disk with no `didChange` — the default case (CLAUDE.md preventive
rules). codegraph shells out to `git ls-files`; doctrine forbids subprocesses, so
discovery and ignore are native.

## Files

| File                                                        | Job                                                                                                                                                                                                                                                                              |
| ----------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `workspace/walker.{hpp,cpp}`                                | Parallel walk: per-directory tasks on the background pool, `openat`/`fdopendir` relative to parent fd, `d_type` to skip `stat`. Windows: `FindFirstFileExW` with `FIND_FIRST_EX_LARGE_FETCH`.                                                                                    |
| `workspace/gitignore.{hpp,cpp}`                             | Own gitignore: per-dir `.gitignore`, `.git/info/exclude`, `core.excludesFile` (parsed from `.git/config` text — no git process), negation, anchoring, `**`, dir-only; compiled per directory, inherited down the walk.                                                           |
| `workspace/defaults.cpp`                                    | Built-in excludes (`node_modules`, `vendor`, `dist`, `build`, `target`, `.venv`, `Pods`, `.next`, `.git`, `.ulsp`, `.codegraph`), size cap 1 MiB parse / 4 MiB index-as-file-node-only, minified/generated detection (mean line > 300 B, `@generated` banners).                  |
| `workspace/config.{hpp,cpp}`                                | Project config `ulsp.toml` (or `.ulsp/config.toml`): include/exclude/extensions/deprioritize/language overrides. **Invalid config throws `ConfigError` naming key + fix** (fail fast — unlike codegraph which warns and skips). Schema doc in `docs/engine/config.md`.           |
| `workspace/file_table.{hpp,cpp}`                            | SoA: path StringId, size, mtime_ns, inode, xxh3-128, lang, gen, flags. Stat fast path + git racy-clean rule. Rename = same hash among deleted+created in one batch ⇒ path remap, ids kept.                                                                                       |
| `watch/inotify.cpp`, `watch/fsevents.cpp`, `watch/rdcw.cpp` | Thin adapters behind one `Watcher` interface (three real impls ⇒ interface justified). Overflow / `MustScanSubDirs` / `ERROR_NOTIFY_ENUM_DIR` ⇒ subtree rescan + `status.watch = degraded`. inotify watch-limit exhaustion ⇒ degraded + periodic rescan, reported, never silent. |
| `watch/debounce.{hpp,cpp}`                                  | Two params: max-wait (default 1 s) + resetting quiet period (default 150 ms); coalesce; diff by content hash; priority split open/visible vs background. Fake clock in tests.                                                                                                    |
| `workspace/settle.{hpp,cpp}`                                | Epoch barrier: `settle(epoch?)` resolves when debounce + reanalysis for all events ≤ now are committed; returns new epoch + changed-file list. Backs LSP `$/ulsp/settle` and MCP `settle`.                                                                                       |
| `workspace/worktree.{hpp,cpp}`                              | Detect git worktrees (`.git` file → `gitdir:`), share the base checkout's cache as a read-only lower layer + per-worktree delta (closes dz worktree blind spot, `developerz.ai apps/runner/src/worktree-contract.ts:230-262`).                                                   |

## Tests (`tests/engine/workspace/`)

- Gitignore golden fixtures generated **offline** with `git check-ignore` and checked
  in (`tests/engine/workspace/fixtures/gitignore/*`) — no git at test runtime.
- Walker: symlink loops, permission-denied dirs (reported, skipped), 100k-file synthetic tree perf smoke.
- Debounce: burst of 500 events ⇒ one batch; quiet-period reset; max-wait bound — fake clock.
- Rename detection; racy-clean; hash-equal touch ⇒ no reindex.
- Watcher integration (label `integration`, Linux lane): write files, `settle`, assert epoch advanced and file table updated within budget.
- Overflow simulation ⇒ rescan path taken and status reports `degraded`.

## Done when

- 100k-file tree walk + hash ≤ 1.5 s warm on 4 cores.
- Single save → settled ≤ 100 ms p99 excluding debounce (bench in 23).
- No `git`/`fork`/`exec` anywhere in `engine/` — **guard**: `scripts/lint/no-subprocess.ts`
  flags `fork(`, `exec*(`, `posix_spawn`, `popen`, `system(`, `CreateProcess` in
  `engine/`, `analysis/`, `daemon/`, `cli/` (except the shim's daemon spawn in 16,
  path-pinned allowlist). This is ADR 0003 made mechanical.
