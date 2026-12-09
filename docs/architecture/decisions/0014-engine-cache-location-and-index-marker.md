# 0014 — Engine cache lives outside the repo; `.ulsp/index.json` is the in-repo contract

**Status:** Accepted
**Date:** 2026-12-07

## Context

- codegraph keeps its SQLite index in `<repo>/.codegraph/`: 1.2 GB on 19k files,
  ~60 GB across 27 boxes, copied with `VACUUM INTO` per review, and worktrees get no
  index ([research](../../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)).
- dz decides "usable index?" by `stat`-ing a path in the repo (dz contract #5,
  [slice 26](../../plans/2026/12/07/101-finish-engine-replace-codegraph/26-dz-cutover.md)).
- During shadow rollout dz runs codegraph and ulsp side by side on the same
  checkout.
- The cache format is internal and rebuildable from source; a path or file other
  tools read is not.

## Decision

- **Cache**: `$XDG_CACHE_HOME/ulsp/<xxh3-64(realpath(root))>/` (fallback
  `~/.cache`; Windows `%LOCALAPPDATA%\ulsp\…`). Directory mode 0700, owner checked
  on open; a foreign-owned dir is refused with the path and the fix.
- **Marker**: `<root>/.ulsp/index.json`, written atomically by `ulsp init` and
  `ulsp sync` only after a complete, consistent checkpoint. Fields: `format`,
  `engine_version`, `cache_dir`, `epoch`, `complete`. Fields are additive; a reader
  ignores unknown fields.
- `.ulsp/` contains its own `.gitignore` (`*`), so it is never committed.
  On POSIX, a shared marker directory can retain an empty, owner-only
  `.marker-staging.<uid>` directory. ULSP uses it for same-filesystem staging
  when the marker directory, workspace root and system temp directory cannot
  safely hold the temporary file. Each write removes its own temporary files.
  Linux prepares the directory's permissions in an owner-only directory before
  publishing it. First publication requires a protected staging location on
  the same mount that can reproduce the checkout's group and ACL inheritance.
  The existing private index cache can serve as that location.
  Marker staging requires a local filesystem where ULSP can verify the entry
  permissions. Use `--no-marker` when the filesystem cannot provide that guarantee.
- Editor and daemon sessions never create `.ulsp/`; only explicit CLI verbs do.
- Absent, unreadable or `complete: false` marker ⇒ index unusable ⇒ MCP `isError`
  ([0012](0012-agent-surface-mcp-tools.md)), CLI exit 3.
- **The cache layout is not a contract** and changes freely (invalidated by version
  header). **The marker path and its fields are** a one-way door.

## Consequences

- Indexes leave the repo: no 1 GB directories in checkouts, no accidental commits,
  worktrees of one repo are distinct caches keyed by realpath and can overlay a
  base.
- dz gets a cheap `stat` plus a small JSON read with no engine call.
- Cleanup is one directory per user (`~/.cache/ulsp`); `ulsp doctor` reports size.
- Moving a checkout changes its realpath and therefore its cache; the first
  `sync` rebuilds. Accepted: correctness over reuse across paths.

## Alternatives rejected

- **Reuse `.codegraph/`.** Collides with codegraph itself during shadow mode, and
  codegraph's tools would read a directory they cannot parse.
- **Full index inside `<repo>/.ulsp/`.** Repeats codegraph's disk and copy costs per
  checkout and per worktree.
- **No in-repo marker; dz queries the engine.** Needs a process start to answer a
  yes/no question dz asks on every job.
- **Marker as an empty file.** Cannot say which engine version or cache it refers
  to; a stale marker would look usable.
- **Cache keyed by repo name or remote URL.** Two checkouts of one repo would share
  and corrupt state.
