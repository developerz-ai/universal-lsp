# MCP front-end

The agent surface ([ADR 0012](../architecture/decisions/0012-agent-surface-mcp-tools.md)).
Code: `engine/src/mcp/`, over the shared JSON-RPC layer in `engine/src/rpc/` and
`engine/src/transport/`. Run it: `ulsp serve --mcp --no-daemon` (runner mode,
[ADR 0013](../architecture/decisions/0013-process-modes-daemon-and-runner.md)).

## Protocol versions

`initialize` answers the client's `protocolVersion` when it is in this list, and the
newest entry otherwise — the client then decides whether to disconnect (MCP
lifecycle). The list is `rpc::mcp_protocol_versions` in
`engine/include/engine/rpc/session.hpp`; this table and that array change together.

| Version      | Why it is supported                                                                                                |
| ------------ | ------------------------------------------------------------------------------------------------------------------ |
| `2025-11-25` | Current revision. Tool names `[A-Za-z0-9_.-]{1,128}`; bad tool arguments are a tool error (`isError`), not -32602. |
| `2025-06-18` | What most hosts send today. No JSON-RPC batching.                                                                  |
| `2025-03-26` | Older SDKs. Its one MUST we would otherwise miss — accepting JSON-RPC batches — is implemented for MCP sessions.   |

Not supported: `2024-11-05` (no tool annotations; a client sending it is answered
with `2025-11-25`). Adding a revision means reading its changelog for MUSTs first.

## Transport

stdio, one JSON-RPC message per line (`\n`, a trailing `\r` tolerated, blank lines
skipped). A line over 64 MiB ends the session: the stream cannot be resynchronised.
stdout carries only protocol messages; logs go to stderr as JSON lines. The process
exits on stdin EOF after answering what is still in flight, on SIGTERM / SIGINT /
SIGHUP, and on parent death (Linux `PR_SET_PDEATHSIG`; macOS kqueue `NOTE_EXIT`).

## Lifecycle

`ping` is answered in every phase. Before `initialize`, any other request is
`InvalidRequest` (-32600) and notifications are dropped. A second `initialize` is
`InvalidRequest`. There is no shutdown request: closing stdin ends the session.

## Requests

| Method                    | Where it runs    | Answer                                                                                                                                        |
| ------------------------- | ---------------- | --------------------------------------------------------------------------------------------------------------------------------------------- |
| `initialize`              | I/O thread       | `protocolVersion`, `capabilities.tools.listChanged: false`, `serverInfo` (`ulsp`, engine version), `instructions` (≤ 1 KiB)                   |
| `ping`                    | I/O thread       | `{}`                                                                                                                                          |
| `tools/list`              | interactive pool | every tool: `name`, `description`, `inputSchema`, `annotations` (`readOnlyHint`, `destructiveHint`, `openWorldHint: false`), `_meta` when set |
| `tools/call`              | interactive pool | `content: [{type: "text", text}]`, `isError`                                                                                                  |
| `notifications/cancelled` | I/O thread       | stops the request's stop token; the cancelled request gets **no** response                                                                    |

`_meta.progressToken` on a request turns `RequestContext::progress` into
`notifications/progress` (`progress` strictly increasing, optional `total`, `message`).

## The index behind the tools

Every code tool answers from the workspace its `projectPath` names: absolute, or
relative to the client's working directory, which is the default (dz contract #1).
The same tool set is served by the daemon and by `--no-daemon` runner mode: the
connection's `session::Session` resolves `projectPath` to a
`session::WorkspaceHost` (`engine/include/engine/session/workspace_host.hpp`,
ADR 0015), created by the first call naming it. The host owns the index on its own
thread: it loads from the engine cache, pumps the native watcher and integrates
changes as they land (an agent's own writes arrive with no protocol signal),
checkpointing as the cache's single writer.

**There is no init step.** A cold repository is indexed on demand: before answering,
the host integrates the files the call's arguments name (symbols, words, paths,
a diff's files) and their imports, two hops deep; the rest follows in background
chunks. The frame's `index:` line says how many files are still pending, and
`settle` waits for them. Tool calls never block on indexing for longer than the
deadline (8 s, under dz's 10 s). Past it, a workspace with no snapshot yet answers
`isError` with `retry_after: 2s`; one whose snapshot lacks the call's files answers
from it as `status: partial` with `retry_after: 1s` — never `ok` or `not_found`. A
`projectPath` that is not a directory is `isError` naming the fix.

`search` and `symbol` take `federated: true` (ADR 0015): `search` asks every other
workspace the process has loaded, `symbol` adds the uses of the symbol in loaded
workspaces that import this one's package. There is no merged graph.

## Tool results

Text, never JSON (ADR 0012), inside one frame (gold-standards tools-and-mcp):

```text
status: ok | partial | not_found | refused | preview | applied | error
summary: <one line>
index: epoch 12 · pending 3 files
retry_after: 1s

<the tool's body>

next: <a concrete follow-up call>
```

The `index:` line carries counts only — a pending path there would read as a
citation to dz's `FILE_REF_RE`. `retry_after:` appears only when a deadline cut the
answer short, in one of two shapes: `status: partial` with `retry_after: 1s` (a
snapshot exists but lacks the call's files), or an `isError` error frame with
`retry_after: 2s` (no snapshot yet: a cold repo or a cache still being read). A
client retries both; neither is an answer.

Errors carry `cause:`, `fix:` and `retry:` lines and `isError: true`: a missing
index, a bad argument (wrong type, out of range, an unknown key — named with the
valid keys), a cursor this server did not issue. "Symbol not found" is **not** an
error: it is `not_found` with the nearest matches. Only an unknown tool name is a
JSON-RPC error (`InvalidParams`, -32602). Booleans are strict: `"yes"` is never
`true`. Unknown keys are refused before any handler runs, for every tool whose schema
says `additionalProperties: false` (`ToolRegistry`, `engine/src/mcp/server.cpp`).

Every symbol on a line carries its handle (`#a3f9c1`, ADR 0009), and every tool
accepts a handle wherever it takes a symbol. Edges the resolver did not prove say
so: `(candidate 1 of 3)`, `(heuristic)`, `(name_unique)`, `(synthesized)`.

### Size

Answers are flat and capped (`engine/include/engine/render/budget.hpp`). Tiers by
indexed file count: 13k / 18k / 24k chars with 4 / 5 / 8 source files, below 150 /
below 500 / above. `budget_chars` (2k–24k) overrides the chars. The cap holds on the
rendered answer; anything cut is marked (`[truncated: …]`,
`... (truncated: lines A-B not shown) ...`, a "Not shown above" list, a `cursor`).
More is reached by paging, never by a bigger answer. Token estimate:
`ceil(bytes / 3.6)`.

### Source

Source is re-read from disk on every answer and checked against the indexed content
hash. A file that drifted is served whole (when it fits) or not at all, never sliced
at stale line numbers. The write tools refuse a drifted file outright, and write
nothing when any file of the edit cannot be replaced. A replacement that still fails
midway is an error listing every file as `written:` or `not written:`; nothing is
rolled back.

## Tools

| Tool                | Kind  | Parameters                                                                                                         | Notes                                                                                                                                                                                                                                                                                                              |
| ------------------- | ----- | ------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `explore`           | read  | `query` (≤ 2000), `max_files` 1–20, `budget_chars`, `dedup` (false)                                                | the dz-parsed layout below; `_meta: {"anthropic/alwaysLoad": true}`                                                                                                                                                                                                                                                |
| `search`            | read  | `query`, `kind`, `lang`, `path` (prefix), `limit` ≤ 100, `cursor`, `federated`                                     | `#handle kind name path:line signature`                                                                                                                                                                                                                                                                            |
| `symbol`            | read  | `handle` or `name`, `file`, `include_code`, `callee_signatures`, `dedup` (true), `federated`                       | every overload; with only `file`, the outline                                                                                                                                                                                                                                                                      |
| `relations`         | read  | `handle`, `direction`, `depth` 1–5, `limit`, `cursor`                                                              | callers / callees / implementations / overrides / tests / imports / importers; certain edges first                                                                                                                                                                                                                 |
| `impact`            | read  | `handles[]`, `diff`, `files_ranges[]` (`path[:a[-b]]`), `depth` 1–8, `limit`                                       | one multi-source reverse walk; risk from fan-in × public API × untested. No `git_range`: reading git needs a subprocess or a git library                                                                                                                                                                           |
| `path`              | read  | `from`, `to`, `max_hops`, `k` (1), `allow_heuristic`                                                               | the source line, edge and provenance of every hop; certain edges only unless `allow_heuristic`                                                                                                                                                                                                                     |
| `map`               | read  | `mode` (repo_map / architecture / file_tree / unreferenced), `focus[]`, `budget_chars`                             | repo_map: personalised PageRank (focus, else the session's focus history, else an ingested profile's hottest definitions), binary-searched to fit; architecture: communities, hubs, import cycles, declared layer violations, docs drift; unreferenced: no static references (exports, entrypoints, tests skipped) |
| `structural_search` | read  | `pattern`, `lang`, `paths[]`, `limit`                                                                              | `$X` one node (a repeated name binds equal text), `$$$` any run; answers the generated tree-sitter query too. Rewrites and rule files: `ulsp sg --rewrite` / `--rules` (cli.md)                                                                                                                                    |
| `status`            | read  | none                                                                                                               | version, uptime, mode, RSS; per workspace: state, cache role, files done/pending, epoch, edges, files/symbols/parse errors/unparsed/failed/level per language, failed files, watcher                                                                                                                               |
| `settle`            | read  | `epoch`, `timeout_ms` ≤ 8000                                                                                       | new epoch, changed files, files that gained or lost parse errors                                                                                                                                                                                                                                                   |
| `edit_symbol`       | write | `handle`, `op` (replace_body / replace_signature / insert_before / insert_after / delete), `text`, `apply` (false) | preview diff; apply writes atomically. Refused: new parse errors, a drifted file, an ambiguous name                                                                                                                                                                                                                |
| `rename`            | write | `handle`, `new_name`, `include_candidates` (false), `apply` (false)                                                | proven sites only; refuses and lists candidate sites unless `include_candidates`                                                                                                                                                                                                                                   |
| `changes_since`     | read  | `epoch` (from any answer's `index:` line)                                                                          | per definition: added / removed / signature / body since that epoch, keyed by symbol key; the host keeps the tail of complete epochs (restarts on reload); `not_found` past it                                                                                                                                     |
| `trace_to_symbols`  | read  | `trace` (≤ 200 000 bytes)                                                                                          | Python, JS/TS, Go, Rust, Java, sanitizer and compiler frames; each in-workspace frame's enclosing definition, handle and callers; library frames counted                                                                                                                                                           |

The write tools are separate tools (`readOnlyHint: false`, `destructiveHint: true`);
preview and apply print the same diff; every call writes one `audit` line to the
cache directory's log (`tool=… target=… apply=… result=…`).

**Session dedup** (Probe's idea): `symbol` references source already sent in this
session instead of resending it (`dedup: false` resends). `explore` does not by
default: one dz session serves many independent prompts, and a reference to an
answer the model never saw is a hole in its context.

## `explore` layout (a public contract, ADR 0012)

dz parses it with `developerz.ai packages/review/src/related-context.ts:373-460` and
developerz.ai `packages/agent/src/repo-qa.ts:54`. Those regexes run over our output in
`tests/engine/mcp/dz_format_test.cpp`; `tests/engine/mcp/fixtures/explore/*.txt` pin
the whole text.

````text
**Exploration: <query>**

Found N symbols across M files.

**Blast radius — what depends on these (update/verify before editing)**

- `Name` (path/file.ext:LINE) — N callers in `pathA`, `pathB` +K more; tests: `pathT`  #handle
- `Other` (path/x.ext:LINE) — 0 callers; no tests found within 3 caller hops  #handle

**Uses of `Name`** (N; M in tests)

- path/caller.ext:LINE in `caller`: `<the site's line>`
- tests: path/x_test.ext (lines 14, 15 +2)

`Name` calls `B` path/b.ext:LINE, `C` path/c.ext:LINE

**Source Code**

**`path/file.ext`** — Name(function), Other(class)

```lang
12	<verbatim line>
... (gap) ...
40	<verbatim line>
```

**Not shown above — explore these names for their source**

- path/y.ext: name:LINE, name:LINE
````

Callers exclude test files: those are the `tests:` segment, behind the `;`.

Two shapes. **Focused** — a query term names a symbol exactly: the named symbols'
uses (each site's line, as grep shows it) and callees replace the neighbours'
bodies, and only the named symbols' source is shown (at most 3 per name; a body over
60 lines shows its first 40 and its last, split by a gap); walked neighbours get a
quarter of the source budget, and only when some term named nothing. **Otherwise** a
`**Relationships**` section (`**calls:**` / `- A → B`, resolved edges only — candidate
edges are guesses) and source chosen by score per character. Namespaces and modules
span whole files: their source is never shown, and the ranking walk does not spread
through them.

## CLI parity

`ulsp explore <query…>`, `ulsp map [focus…] --mode …` and
`ulsp sg <pattern> --lang <id> [paths…]` print the same text through the same answer
functions (`engine/include/engine/mcp/code_tools.hpp`); `search`, `symbol`,
`relations`, `impact` and `path` have their own verbs (slice 14).

## Performance

`engine_mcp_bench <root> [samples]` (an optimised build with tests, after
`ulsp init <root>`) times the tool handlers end to end: argument parsing, query,
rendering, budget. Targets: `relations` / `impact` at depth 5 p99 ≤ 50 ms,
`explore` p99 ≤ 300 ms.

## Adding a tool

One file in `engine/src/mcp/tools/` exporting a `ToolSpec` factory, declared in
`engine/include/engine/mcp/code_tools.hpp` and registered in `mcp::code_tools`
(`engine/src/mcp/code_tools.cpp`) — the registry the `ulsp` binary hands the runner.
`ToolRegistry::add` rejects a bad name, a duplicate, a schema whose `type` is not
`object`, or `_meta` that is not a JSON object, at startup. The tool set is fixed for
the server's life. A new tool name needs an amendment to ADR 0012. Descriptions state
facts, never orders (pinned by
`EngineMcpConformance.DescriptionsAndInstructionsStateFactsNotOrders`).
