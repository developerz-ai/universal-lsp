# 0017 — Git history and profiles come in as piped text; no git reader in the engine

**Status:** Accepted
**Date:** 2026-12-08

## Context

- Plan 101 slice 21 F13 (co-change edges, symbol blame) and F14 (profile-aware
  ranking) need data the index does not have: which files change together, who last
  touched a definition, where the time goes.
- [0003](0003-no-external-language-servers.md): the engine spawns no process. Running
  `git log` or a profiler from the engine is out, and so is `--git-range` on `affected`.
- The deferred question was a native git object reader: libgit2 (GPLv2 with a linking
  exception — not in the [0011](0011-vendored-dependency-set.md) allowlist) or our own
  pack/zlib/delta reader (a large, security-sensitive parser of untrusted bytes for a
  feature that needs one pass over history, rarely).
- Every user of these features already has the producer: `git` itself, and a profiler
  that exports folded stacks.

## Decision

- **History is ingested as text the user pipes in.** Use
  `git log --format=tformat:%x00%H --name-only --no-color --no-decorate | ulsp ingest-cochange`
  so a NUL-prefixed hash distinguishes each commit from its file paths.
  Use `git blame --line-porcelain <file> | ulsp ingest-blame` and
  `ulsp ingest-profile <folded>`. Parsing is pure and tested; the result lands in
  `<cache dir>/history/*.tsv`, keyed by workspace path or symbol handle
  ([0009](0009-symbol-key-and-wire-identity.md)), replaced whole by the next ingest.
- **Diff ranges likewise**: `--git-range` is refused with the pipe that does it
  (`git diff A..B | ulsp affected --diff -`).
- **History is shown, not resolved into the graph.** `symbol` answers carry `last
  changed`, `profile:` and `changes with:` lines; `map` (repo_map) ranks around the
  hottest definitions when no focus is given. No `co_changes` edge is written: the
  graph stays a function of the source text, so a checkpoint never depends on which
  history a user happened to pipe in.
- No native git object reader, and no libgit2.

## Consequences

- Zero new parser of untrusted binary input; zero new dependency; the engine still
  spawns nothing.
- Fresh history needs the user (or their CI, or an agent hook) to re-run the pipe.
  Stale history is visible: every line names its date or count.
- The `co_changes` edge kind stays in the vocabulary unused until a decision puts
  history into the graph; queries already treat it as "not a dependency".

## Alternatives rejected

- **Spawn `git`.** Violates 0003; the daemon must work where `git` is absent or
  sandboxed out.
- **libgit2.** License outside the allowlist, a large C surface, and a second source
  of truth for repository state beside the working tree we already read.
- **Our own pack reader.** Months of work and a fuzzing burden for a once-a-day ingest
  that `git log` already answers in milliseconds.
- **Co-change edges in the graph.** Makes the index depend on out-of-band input and
  invalidates checkpoints on every ingest; revisit when a query needs to traverse them.
