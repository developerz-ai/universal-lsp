# The `ulsp` command line

One binary. Batch verbs run the engine in-process (runner mode, [ADR 0013](../architecture/decisions/0013-process-modes-daemon-and-runner.md)),
answer, and exit. Logic lives in `engine/src/cli/`; `cli/main.cpp` only forwards
argv. Answers come from the same engine calls (`engine/index/queries.hpp`) and the
same renderers (`engine/render/answers.hpp`) the MCP tools use.

## Exit codes — verdicts, not just success

| Code | Meaning                                                                                                                     |
| ---- | --------------------------------------------------------------------------------------------------------------------------- |
| 0    | ok                                                                                                                          |
| 1    | verdict false: `status --strict` stale, `cycles` found, no such symbol / no path, `cache prune` left a cache that should go |
| 2    | usage: unknown verb or flag, bad value, missing operand, not a directory                                                    |
| 3    | index unusable: none built, or the checkpoint was rejected (run `ulsp init`)                                                |
| 4    | internal error (a bug: report it)                                                                                           |

Pinned by `engine_cli_verbs_test.CliVerbs.ExitCodeTable`.

## `--json`: one envelope

```json
{"status": "ok", "summary": "changed 1 files", "data": {...}, "next": ["ulsp sync /repo"]}
```

`status` is `ok | false | usage | unusable | error` (the exit code, spelled). `data.index`
carries `epoch`, `pending_files` (changed on disk, not integrated yet), `pending` (up to
20 paths), `reconciled`, `cache_dir` and `load` timings. Positions are 1-based lines.
`status`, `init` and `index --rebuild` add `edges`, `parse_errors`, `unparsed`, `failed`,
`languages` (per language: `files`, `symbols`, `parse_errors`, `unparsed`, `failed`) and
`failures` (`path` and `reason` of every file whose extraction failed — indexed as a file
without symbols; one bad file never fails the index).

## Index lifecycle

| Command                         | Does                                                                                                                                       |
| ------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------ |
| `ulsp init [path]`              | Builds the index, or repairs a broken one (a rejected checkpoint is discarded, logged, rebuilt). Writes the marker.                        |
| `ulsp sync [path]`              | Integrates what changed since the last sync; prints `changed N files`. A no-op decodes nothing but the file table.                         |
| `ulsp index [path] --rebuild`   | Full rebuild from source. Never implied.                                                                                                   |
| `ulsp index snapshot <dir>`     | A consistent copy of the index (hardlinks on one filesystem) under a live writer.                                                          |
| `ulsp settle [path]`            | Integrates every change on disk now: `sync` minus the marker.                                                                              |
| `ulsp status [path] [--strict]` | Usable and fresh? `--strict` exits 1 unless the marker is complete and nothing is pending (CI).                                            |
| `ulsp doctor [path]`            | One row per thing that can drift: engine, cache dir (owner, size), index, marker, watch limit, grammar ABI and extractor pin per language. |

`init`, `sync` and `index --rebuild` take `--no-marker` (do not write `<root>/.ulsp/`;
for read-only checkouts and measurements) and `--base <dir>` (start from another
index: a snapshot, another checkout's cache — see [cache.md](cache.md#overlay)).

## Questions

Every question verb takes `--root <path>` (default: the current directory) and `--json`.

| Command                                         | Answers                                                                                                                                                                                                                                                                                                                    |
| ----------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `ulsp search <words...> [--limit N]`            | Ranked symbols for names, qualified names or a plain question.                                                                                                                                                                                                                                                             |
| `ulsp symbol <spec> [--limit N]`                | Where it is: kind, `path:start-end`, handle, signature, doc, edge counts, PageRank.                                                                                                                                                                                                                                        |
| `ulsp relations <spec>`                         | Incoming and outgoing edges by kind; JSON `callers` / `callees` are call edges only. Certain edges (`certain()`: resolved or name_unique); the rest (heuristic, candidate, synthesized) counted (`+K uncertain`, JSON `uncertain_incoming`/`_outgoing`), listed with `--allow-heuristic`.                                  |
| `ulsp impact <spec...> \| --diff <file\|->`     | Reverse dependency walk over certain edges: dependents by depth, files, tests; `+K uncertain dependents` (JSON `uncertain`; heuristic, candidate or synthesized edges) not followed unless `--allow-heuristic`, which marks a dependent `heuristic` when no certain route reaches it (ADR 0010). `--depth` (3), `--limit`. |
| `ulsp path <from> <to> [--allow-heuristic]`     | Shortest path over certain edges, each hop's edge and provenance; exit 1 if none.                                                                                                                                                                                                                                          |
| `ulsp affected [files...] [--stdin] [--diff f]` | Test files affected, one per line (CI test selection). Nothing else on stdout. Follows heuristic edges too: selection over-selects on purpose.                                                                                                                                                                             |
| `ulsp cycles [path]`                            | Import cycles; exit 1 when there are any.                                                                                                                                                                                                                                                                                  |

A symbol spec is a handle (`#a1b2c3`, ADR 0009), `path:Qualified.name`, `Qualified.name`
(`A::b` and `A#b` accepted) or a bare name. Lookups never guess: an unknown spec is
exit 1 with a `ulsp search` suggestion. `--diff` reads `git diff` output from a file or
stdin; there is no `--git-range`, because running `git` is a process spawn
([ADR 0003](../architecture/decisions/0003-no-external-language-servers.md)) — pipe it:
`git diff A..B | ulsp affected --diff -`.

Questions read the last checkpoint and reconcile it with the disk by stat; files
changed since are reported (`data.index.pending_files`, and a `note:` line in text
mode), not integrated — that is `sync`'s job, and keeps answers read-only.

## Cache

| Command                                                      | Does                                                                                                                             |
| ------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------- |
| `ulsp cache ls [--json]`                                     | Every workspace cache under `<cache home>/ulsp/`: dir, state, size, last use, root. Deletes nothing.                             |
| `ulsp cache prune [--older-than <dur>] [--dry-run] [--json]` | Deletes caches unused past the TTL, or whose root is gone or replaced. Exit 1 when one that should go was left (in use, unsafe). |

States: `fresh`, `stale`, `orphaned`, `replaced`, `in-use`, `skipped`
([cache.md](cache.md#hygiene)). `--older-than` takes the `ULSP_CACHE_TTL` syntax:
`<n><s|m|h|d|w>` (`7d`, `12h`), or `0` for "never by age"; anything else is exit 2.
Every other verb also runs the automatic sweep after answering, at most once a day
(`<cache home>/ulsp/.sweep`); its warnings go to stderr and never change the exit
code. `ULSP_CACHE_TTL` (default `7d`, `0`: no automatic sweep) applies to both;
a malformed value is exit 2.

## Also

`ulsp --version` prints bare `X.Y.Z` (dz contract #9). `ulsp serve --mcp|--lsp --no-daemon`
serves one session over stdio and exits on EOF or parent death.

## Serving

| Command                                                                  | Does                                                                                                |
| ------------------------------------------------------------------------ | --------------------------------------------------------------------------------------------------- |
| `ulsp serve --lsp\|--mcp`                                                | The shim: through the shared per-user daemon, spawned on first use ([daemon.md](daemon.md)).        |
| `ulsp serve --mcp --no-daemon`                                           | Runner mode: the engine in this process; exits on stdin EOF or parent death; writes only the cache. |
| `ulsp daemon status` / `stop`                                            | Every workspace the daemon serves (exit 1 when none runs) / drain and exit.                         |
| `ulsp daemon stats`                                                      | Threads, anon/mapped RSS, context switches, sessions, loaded workspaces, at rest or not.            |
| `ulsp service install\|uninstall\|status [--dry-run] [--memory-high 4G]` | Writes / removes the systemd (launchd) user units; prints the `systemctl` command, never runs it.   |

Environment, both serving modes: `ULSP_MEMORY_BUDGET` (`512M`, `2G`), `ULSP_WORKSPACE_GRACE_MS`,
`ULSP_DAEMON_IDLE_EXIT_MS` (`0`: never exit), `ULSP_CACHE_TTL` (`7d`; `0`: no sweep). A malformed
value is exit 2, never a silent default.

`ulsp hook pre-tool-use` is the Claude Code PreToolUse hook on Grep / Glob
([packaging/agents](../../packaging/agents/README.md)): it reads the hook event on
stdin and, when the pattern's words name indexed definitions, prints them with the one
`explore` call as non-blocking `additionalContext`. It answers from the last checkpoint's
symbol table alone — the mapped VIEW columns, checksummed; never the facts, records or
graph, and no disk walk (a few ms on a 24k-file repo) — and fails open: nothing to say prints nothing; a problem (a
malformed or oversized event, an unusable index, a usage error) prints one stderr line;
both **exit 0** — Claude Code reads exit 2 from a PreToolUse hook as "block
the call", so this verb sits outside the exit-code table above.
