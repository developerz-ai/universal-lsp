# The `ulsp` command line

One binary. Batch verbs run the engine in-process (runner mode, [ADR 0013](../architecture/decisions/0013-process-modes-daemon-and-runner.md)),
answer, and exit. Logic lives in `engine/src/cli/`; `cli/main.cpp` only forwards
argv. Answers come from the same engine calls (`engine/index/queries.hpp`) and the
same renderers (`engine/render/answers.hpp`) the MCP tools use.

## Exit codes — verdicts, not just success

| Code | Meaning                                                                                                                                                                                                                                                |
| ---- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 0    | ok                                                                                                                                                                                                                                                     |
| 1    | verdict false: `status --strict` stale, `cycles` / `check-layers` / `check-docs` / `sg --rules` found something, no such symbol / no path, `sg --rewrite` refused a file, an `ingest-*` that mapped nothing, `cache prune` left a cache that should go |
| 2    | usage: unknown verb or flag, bad value, missing operand, not a directory                                                                                                                                                                               |
| 3    | index unusable: none built, the checkpoint was rejected (run `ulsp init`), or a gate (`check-layers`, `check-docs`, `sg --rules`/`--rewrite`) saw files changed since the last sync (run `ulsp sync`)                                                  |
| 4    | internal error (a bug: `ulsp report`)                                                                                                                                                                                                                  |

Pinned by `engine_cli_verbs_test.CliVerbs.ExitCodeTable`.

## `--json`: one envelope

```json
{"status": "ok", "summary": "changed 1 files", "data": {...}, "next": ["ulsp sync /repo"]}
```

`status` is `ok | false | usage | unusable | error` (the exit code, spelled). `data.index`
carries `epoch`, `pending_files` (changed on disk, not integrated yet), `pending` (up to
20 paths), `reconciled`, `cache_dir` and `load` timings. Positions are 1-based lines.
`status`, `init` and `index --rebuild` add `edges`, `parse_errors`, `unparsed`, `failed`,
`languages` (per language: `level`, `files`, `symbols`, `parse_errors`, `unparsed`, `failed`) and
`failures` (`path` and `reason` of every file whose extraction failed — indexed as a file
without symbols; one bad file never fails the index). `level` is `T2`, `T1+tags` or `T1`
([languages.md](../plugins/languages.md)); `config` files have none.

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

Every question verb takes `--json`; those without a `[path]` operand also take `--root <path>`
(default: the current directory). `cycles`, `check-layers` and `check-docs` take the workspace as
that positional `[path]`.

| Command                                         | Answers                                                                                                                                                                                 |
| ----------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `ulsp search <words...> [--limit N]`            | Ranked symbols for names, qualified names or a plain question.                                                                                                                          |
| `ulsp symbol <spec> [--limit N]`                | Where it is: kind, `path:start-end`, handle, signature, doc, edge counts, PageRank.                                                                                                     |
| `ulsp relations <spec>`                         | Incoming and outgoing edges by kind; JSON `callers` / `callees` are call edges only.                                                                                                    |
| `ulsp impact <spec...> \| --diff <file\|->`     | Reverse dependency walk: dependents by depth, files, tests. `--depth` (3), `--limit`.                                                                                                   |
| `ulsp path <from> <to> [--allow-heuristic]`     | Shortest path over certain edges, each hop's edge and provenance; exit 1 if none.                                                                                                       |
| `ulsp path <from> <to> --k N`                   | The MCP `path` answer instead: up to N (1-5) routes of at most 6 hops, best first, with each hop's source line while the file is as indexed; JSON `data.text` holds it. Exit 1 if none. |
| `ulsp affected [files...] [--stdin] [--diff f]` | Test files affected, one per line (CI test selection). Nothing else on stdout.                                                                                                          |
| `ulsp cycles [path]`                            | Import cycles; exit 1 when there are any.                                                                                                                                               |
| `ulsp check-layers [path]`                      | Certain dependencies that break `ulsp.toml` `[layers.*]` ([config.md](config.md#layers)); exit 1 when any, exit 2 when no layer is declared.                                            |
| `ulsp check-docs [path]`                        | Code spans in Markdown prose and tables, shaped like `Store.fetch`, that name no definition or indexed file; exit 1 when any.                                                           |
| `ulsp trace [file\|-]`                          | `trace_to_symbols`: each frame of a stack trace (stdin by default) in this workspace, its enclosing definition and callers.                                                             |
| `ulsp changes --since <dir>`                    | Definitions added, removed, or changed in signature or body since a `ulsp index snapshot <dir>`; a moved definition is no change.                                                       |

A symbol spec is a handle (`#a1b2c3`, ADR 0009), `path:Qualified.name`, `Qualified.name`
(`A::b` and `A#b` accepted) or a bare name. Lookups never guess: an unknown spec is
exit 1 with a `ulsp search` suggestion. `--diff` reads `git diff` output from a file or
stdin. `--git-range A..B` is refused (exit 2) naming the pipe that does it, because
running `git` is a process spawn
([ADR 0003](../architecture/decisions/0003-no-external-language-servers.md)):
`git diff A..B | ulsp affected --diff -`.

Questions read the last checkpoint and reconcile it with the disk by stat; files
changed since are reported (`data.index.pending_files`, and a `note:` line in text
mode), not integrated — that is `sync`'s job, and keeps answers read-only.

## MCP parity

`ulsp explore <query...>`, `ulsp map [focus...] [--mode repo_map|architecture|file_tree|unreferenced]`,
`ulsp sg <pattern> --lang <id> [paths...]` and `ulsp trace` print the same text as the MCP
tools `explore`, `map`, `structural_search` and `trace_to_symbols` ([mcp.md](mcp.md)).
`map --mode unreferenced` lists definitions with no static reference — never "dead":
exported definitions, plugin entrypoints, tests, overrides and dunders are skipped, and
reflection is invisible.

`ulsp sg` also filters, edits and gates:

| Command                                                                                                  | Does                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| -------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `ulsp sg <pattern> --lang <id> [paths...] --inside <pattern>` (and `--has`, `--not-inside`, `--not-has`) | `structural_search`'s `rules`: keeps a match only when every rule given holds ([mcp.md](mcp.md)). Not with `--rewrite` or `--rules` (exit 2).                                                                                                                                                                                                                                                                                                                                                                          |
| `ulsp sg <pattern> --lang <id> [paths...] --rewrite <template>`                                          | Replaces every match; `$X` in the template is the match's binding. Writes atomically; prints the diff. A file whose rewrite adds parse errors is refused and left alone (exit 1). When any other file cannot be replaced (access rules, a read-only directory) nothing is written and it is named in `refused` (exit 4; exit 1 when it only changed meanwhile). A write that still fails midway lists `written:` / `not written:` files; JSON `files` then holds the written ones and `not_written` the rest (exit 4). |
| `... --rewrite <template> --dry-run`                                                                     | The same diff, nothing written.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| `ulsp sg --rules <file>`                                                                                 | Each `[rule.<id>]` (`lang`, `pattern`, optional `message`, `paths`) of a TOML file runs as a lint rule; `path:line: id: message` per match; exit 1 on any.                                                                                                                                                                                                                                                                                                                                                             |

A `$$$` run is not captured, so a template may not use one; a match nested in an earlier
match is left for the next run.

## Export, import, history

The graph goes out for other tools; precise indexes and history come in as files or
pipes. The engine runs no git and no profiler ([ADR 0017](../architecture/decisions/0017-git-history-as-piped-text.md)).

| Command                                                                                                | Does                                                                                                                                                                                                                                                      |
| ------------------------------------------------------------------------------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `ulsp export --jsonl <file\|->`                                                                        | One JSON object per line: every node (`id`, `kind`, `name`, `path`, `line`, `end_line`, `handle`), then every edge (`from`, `to`, `kind`, `provenance`, `candidates`, `certain`).                                                                         |
| `ulsp export --graphml <file\|->`                                                                      | GraphML 1.0 with the same attributes (yEd, Gephi, NetworkX).                                                                                                                                                                                              |
| `ulsp export --scip <file\|->`                                                                         | A SCIP index: a document per indexed file, a definition occurrence per symbol, a reference occurrence per proven reference site. Symbols are `ulsp . . . <path>/<descriptors>`; ranges are UTF-8 code units.                                              |
| `ulsp export --sqlite <file>`                                                                          | A SQLite database (`meta`, `files`, `nodes`, `edges`, indexed) for ad-hoc SQL. The file must not exist (an open database is never replaced). An export only: nothing reads it back, and no query path touches SQLite (`scripts/lint/sqlite-boundary.ts`). |
| `ulsp import --scip <file\|->`                                                                         | Measures the graph against a precise SCIP index from a compiler-backed indexer: references our graph proves, ones only a candidate or heuristic edge covers (SCIP settles them), and ones we miss, with examples. Never rewrites the graph.               |
| `git log --format=tformat:%x00%H --name-only --no-color --no-decorate -n 2000 \| ulsp ingest-cochange` | Files changed in the same commit (commits over 64 files skipped). `symbol` answers then say `changes with: a.ts (5), ...`.                                                                                                                                |
| `git blame --line-porcelain f \| ulsp ingest-blame f`                                                  | Who last changed each definition of `f` (lines placed by their current number, so renames are fine; other files' blame is kept), and when: `last changed 2026-12-01 by Ann (1a2b3c4)` in `symbol` answers.                                                |
| `ulsp ingest-profile <folded>`                                                                         | A folded-stack profile (`a;b;c 42`): samples per definition. `symbol` answers show them; `map` (repo_map) without a focus ranks around the hottest definitions.                                                                                           |

File exports require a new destination. Choose another path or remove the previous export first.
Pass `-` for raw stdout. `--json` requires a named output file.

SCIP reference comparisons require embedded source matching the indexed bytes in both the reference
and definition documents. Textless indexes report declaration position matches separately from
source-verified matches. Their references count as unverified and are excluded from the proven
percentage.

SCIP exports embed the indexed source text for documents with occurrences so
comparison can detect stale positions. Blame ingest requires a fresh index and
porcelain line contents that match the indexed file.

History lives in `<cache dir>/history/*.tsv`, replaced whole by the next ingest of its
kind, keyed by path or symbol handle (so it survives line shifts).

## Measuring

`ulsp bench [path] [--runs N]` times a cold index, a warm open, a no-op sync and the
median of `search` and `explore` answers, in a throwaway cache: the user's index is not
touched.

## Reporting a bug

`ulsp report [--out <file>] [--include-paths]` writes a Markdown file with the build, the
newest crash files, the daemon's counters, setting names, the places of recent log lines
and this workspace's counts, and prints the address of the issue form filled in and the
`gh issue create` command that posts the file as an issue. It holds
no source, query, file or symbol name, and sends nothing
([crash-reports.md](crash-reports.md)). `ulsp status` and `ulsp daemon status` say once
that there is a new crash file (`data.crash` and `next` in `status --json`); their exit
codes do not change.

## Plugins

| Command                                            | Does                                                                                                    |
| -------------------------------------------------- | ------------------------------------------------------------------------------------------------------- |
| `ulsp plugin install [<git-url>[@<ref>]] [--root]` | Fetches the forge archive, validates it, pins commit + content hash in `ulsp.lock`. No URL: fetch pins. |
| `ulsp plugin update` / `remove` / `list`           | Re-pin, unpin, or list pins with their store state (`modified` when the stored tree no longer hashes).  |
| `ulsp plugin check <dir>`                          | Validates a plugin directory against the schema and the official set, without installing it.            |

Fetching is the CLI's job only: the daemon never fetches. Design and lockfile format:
[ADR 0018](../architecture/decisions/0018-plugins-from-forge-archives-pinned-by-content.md),
[distribution](../plugins/distribution.md).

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

## Examples

Replayed against `tests/engine/fixtures/polyglot` after `ulsp init` by
`engine_cli_doc_examples_test`: each `$ ulsp ...` line runs, and its stdout must be the
lines below it exactly (`# exit N`: a non-zero exit code).

```console
$ ulsp search parseConfig --limit 2
1 matches for "parseConfig"
  function   parseConfig                  src/config.ts:2  #ca17fc
$ ulsp affected src/config.ts
test/config.test.ts
$ ulsp cycles  # exit 1
1 import cycles
  cycle: src/log.ts src/main.ts
$ ulsp check-docs
0 stale code references in the docs
```

```console
$ ulsp sg 'parseConfig($X)' --lang typescript src/
status: ok
summary: 1 matches in 1 of 3 typescript files
index: epoch 1 · pending 0 files

query: ((call_expression . function: (identifier) @_c0 . arguments: (arguments . (_) @X .) .) @__match
(#eq? @_c0 "parseConfig"))

src/main.ts
  5	  const config = parseConfig("ulsp.toml");
     in function main (src/main.ts:4) #3fd5ab
     $X = "ulsp.toml"
$ ulsp sg 'parseConfig($X)' --lang typescript --rewrite 'parseConfig($X, true)' --dry-run src/
--- a/src/main.ts
+++ b/src/main.ts
@@ -2,6 +2,6 @@
 import { log } from "./log";

 export function main(): void {
-  const config = parseConfig("ulsp.toml");
+  const config = parseConfig("ulsp.toml", true);
   log(config.path);
 }
1 replacements in 1 files (dry run: nothing written)
$ ulsp affected --git-range main..HEAD  # exit 2
```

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
`ULSP_WORKSPACE_IDLE_MS` (an unused workspace is unloaded under its sessions; default 1 h), `ULSP_DAEMON_IDLE_EXIT_MS` (`0`: never exit), `ULSP_CACHE_TTL` (`7d`; `0`: no sweep). A malformed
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
