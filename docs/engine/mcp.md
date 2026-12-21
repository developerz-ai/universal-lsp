# MCP front-end

The agent surface ([ADR 0012](../architecture/decisions/0012-agent-surface-mcp-tools.md)).
Code: `engine/src/mcp/`, over the shared JSON-RPC layer in `engine/src/rpc/` and
`engine/src/transport/`. Run it: `ulsp serve --mcp` (through the shared daemon; `--no-daemon` for one process per session,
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
the client spawned (the shim, or the runner with `--no-daemon`) exits on stdin EOF after
answering what is still in flight, on SIGTERM / SIGINT / SIGHUP, and on parent death
(Linux `PR_SET_PDEATHSIG`; macOS kqueue `NOTE_EXIT`). The shared daemon behind a shim
does not: it ends that session and exits by its own idle rule
([daemon.md](daemon.md)).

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

| Tool                | Kind  | Parameters                                                                                                         | Notes                                                                                                                                                                                                                                                                                                                                         |
| ------------------- | ----- | ------------------------------------------------------------------------------------------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `explore`           | read  | `query` (≤ 2000), `max_files` 1–20, `budget_chars`, `dedup` (false)                                                | the dz-parsed layout below; `_meta: {"anthropic/alwaysLoad": true}`                                                                                                                                                                                                                                                                           |
| `search`            | read  | `query`, `kind`, `lang`, `path` (prefix), `limit` ≤ 100, `cursor`, `federated`                                     | `#handle kind name path:line signature`                                                                                                                                                                                                                                                                                                       |
| `symbol`            | read  | `handle` or `name`, `file`, `include_code`, `callee_signatures`, `dedup` (true), `federated`                       | every overload; with only `file`, the outline                                                                                                                                                                                                                                                                                                 |
| `relations`         | read  | `handle`, `direction`, `depth` 1–5, `limit`, `cursor`                                                              | callers / callees / implementations / overrides / tests / imports / importers; certain edges first                                                                                                                                                                                                                                            |
| `impact`            | read  | `handles[]`, `diff`, `files_ranges[]` (`path[:a[-b]]`), `depth` 1–8, `limit`                                       | one multi-source reverse walk; risk from fan-in × public API × untested. No `git_range`: reading git needs a subprocess or a git library (ADR 0017); pipe `git diff A..B` into `diff`                                                                                                                                                         |
| `path`              | read  | `from`, `to`, `max_hops` 1–12 (6), `k` 1–5 (1), `allow_heuristic`                                                  | the source line, edge and provenance of every hop; certain edges only unless `allow_heuristic`. `k` > 1: alternatives, below                                                                                                                                                                                                                  |
| `map`               | read  | `mode` (repo_map / architecture / file_tree / unreferenced), `focus[]`, `budget_chars`                             | repo_map: personalised PageRank (focus, else the session's focus history, else an ingested profile's hottest definitions), binary-searched to fit; architecture: communities, hubs, import cycles, declared layer violations, docs drift; unreferenced: no static references (exports, entrypoints, tests skipped)                            |
| `structural_search` | read  | `pattern`, `lang`, `paths[]`, `limit`, `rules` (`inside`, `has`, `not: {inside, has}`)                             | `$X` one node (a repeated name binds equal text), `$$$` any run; answers the generated tree-sitter query too. `rules`: below. Rewrites and lint rule files: `ulsp sg --rewrite` / `--rules` (cli.md)                                                                                                                                          |
| `status`            | read  | none                                                                                                               | version, uptime, mode, RSS; per workspace: state, cache role, files done/pending, epoch, edges, files/symbols/parse errors/unparsed/failed/level per language, failed files, watcher (`native, ok` or `native, degraded` plus a `watch_problem:` line naming the reason and fix), skipped files by reason (size, binary, symlink, unreadable) |
| `settle`            | read  | `epoch`, `timeout_ms` ≤ 8000                                                                                       | new epoch, changed files, files that gained or lost parse errors                                                                                                                                                                                                                                                                              |
| `edit_symbol`       | write | `handle`, `op` (replace_body / replace_signature / insert_before / insert_after / delete), `text`, `apply` (false) | preview diff; apply writes atomically. Refused: new parse errors, a drifted file, an ambiguous name                                                                                                                                                                                                                                           |
| `rename`            | write | `handle`, `new_name`, `include_candidates` (false), `apply` (false)                                                | proven sites only; refuses and lists candidate sites unless `include_candidates`                                                                                                                                                                                                                                                              |
| `changes_since`     | read  | `epoch` (from any answer's `index:` line)                                                                          | per definition: added / removed / signature / body since that epoch, keyed by symbol key, and `moved` / `renamed` (below); the host keeps the tail of complete epochs (restarts on reload); `not_found` past it                                                                                                                               |
| `trace_to_symbols`  | read  | `trace` (≤ 200 000 bytes)                                                                                          | Python, JS/TS, Go, Rust, Java, sanitizer and compiler frames; each in-workspace frame's enclosing definition, handle and callers; library frames counted                                                                                                                                                                                      |

The write tools are separate tools (`readOnlyHint: false`, `destructiveHint: true`);
preview and apply print the same diff; every call writes one `audit` line to the
cache directory's log (`tool=… target=… apply=… result=…`).

A C or C++ function declared in a header and defined once is one symbol to
`relations`, `impact`, `explore`, `path`, `trace_to_symbols` and `rename`
([ADR 0020](../architecture/decisions/0020-one-cpp-function-several-declarations.md)):
either handle lists every caller, each once. `path` shows the step from the
declaration to the definition as a `defines` edge.

**Session dedup** (Probe's idea): `symbol` references source already sent in this
session instead of resending it (`dedup: false` resends). `explore` does not by
default: one dz session serves many independent prompts, and a reference to an
answer the model never saw is a hole in its context.

### Routes

What a web framework serves is a symbol of kind `route`, named by method and path:
`search {"query":"/users/:id"}` finds it, `GET /users/:id` is its name wherever a
handle is taken. Its `calls` edge leads to the function that serves it, so
`relations` of a handler lists its routes, `impact` of anything below one ends at the
routes affected, and `path` goes from a route to a function. An action found by a
naming convention (Rails `users#show`, a `resources` route's action) is a `heuristic`
edge: `relations`, `impact` and `path` follow it only with `allow_heuristic: true`.
`rename` refuses a route: its name is no identifier. What is read of each framework, and what is not:
[Routes](../plugins/authoring.md#routes).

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

### `path` with `k` > 1

`k` asks for the `k` best routes instead of the best one: loopless, each through a
different sequence of symbols (two edges between the same two symbols are one hop),
best first — fewest uncertain hops, then fewest hops, then a fixed order, so the same
index gives the same list. `k: 2` is always a prefix of `k: 3`. Each route is headed
`path N: H hops` and laid out as the single path is; `k: 1` (the default) keeps the
unheaded layout.

```text
summary: 2 paths from kp_top to kp_target (2, 3 hops); no other path within 6 hops

path 1: 2 hops
   function kp_top (pkg/kpaths.py:13) #…
 → function kp_short (pkg/kpaths.py:5) #…  [calls]
 → function kp_target (pkg/kpaths.py:1) #…  [calls]

path 2: 3 hops
   …
```

Every route is at most `max_hops` long, and the walks that look for routes stay within
`max_hops` of their start (the first one and every deviation), so a deadline is spent
on routes that can be shown. Two walks are **not** bounded by `max_hops`, and run only
after the routes are settled, to explain the answer. When nothing fits: the shortest
route of any length, counted in hops — with `allow_heuristic` that may be a guessed
route, shorter than the certain one the answer's order prefers (`the shortest path is N
hops, over max_hops M`) — or, on certain edges, whether a guessed route exists. And
with `allow_heuristic`, when the best route that fits guesses: a longer route guessing
less (`; the route with the fewest uncertain hops is N hops, over max_hops M`, `k` > 1).
`k: 1` first takes the single unbounded walk it always did and answers with it when it
fits; with `allow_heuristic`, when that route is too long, a guessed route that fits is
shown instead of `not_found`.

The summary accounts for every route asked for: `; no other path within M hops` when
fewer than `k` fit. Every walk polls the deadline as it runs. A search for routes it
cut is `status: partial` with `retry_after`, also when no route was found yet — an
unfinished search is never `not_found`. A cut explaining walk takes nothing back: the
routes shown stand, and a `not_found` then says `within M hops; deadline reached before
a longer one was looked for` — or, for `k: 1` on certain edges, where the one walk
finished and only the probe for a guessed route was cut, `no certain dependency path
…; deadline reached before guessed routes were looked for`. Certain edges only unless `allow_heuristic`, as for one
path. The CLI's `ulsp path` answers one path, and
with `--k N` this.

### `structural_search` rules

`rules` keeps a match only when every rule given holds. Each rule is itself a pattern
in the same language, with its own metavariables (`$X` in a rule does not bind the
main pattern's `$X`):

| Rule         | Keeps a match when                            |
| ------------ | --------------------------------------------- |
| `inside`     | it lies within a match of the rule's pattern  |
| `has`        | a match of the rule's pattern lies within it  |
| `not.inside` | no match of the rule's pattern encloses it    |
| `not.has`    | no match of the rule's pattern lies within it |

"Within" is syntax ancestry, strict: a node is neither inside itself nor has itself,
but a call that is a whole statement is inside that statement even where the two span
the same bytes. `limit` counts kept matches. A file whose search was cancelled midway
is not answered (a rule that did not finish proves no absence): the answer is
`partial`. The answer repeats the rules under the query (`rules: inside `…`; not
has `…``); a rule that does not parse is `isError` naming the rule.

```json
{
  "pattern": "fetch($URL, $$$)",
  "lang": "typescript",
  "rules": { "inside": "class $C { $$$ }", "not": { "has": "await $X" } }
}
```

`structural_search` reads every candidate file but parses few: a file is parsed only
when it contains every literal leaf of the pattern (and of each `inside` / `has`
rule) as bytes, and then once for the pattern and all its rules. The byte search is
sound — the query compares those leaves with `#eq?`, so a file without one cannot
match (`EngineStructuralPrefilter.NeverDropsATrueMatch`). A pattern of metavariables
only (`$A == $B`) has no literal and parses every file.

### `changes_since`: moved and renamed definitions

A definition cut from one file or scope and pasted into another unchanged is one
line, at its new place, with the new key's handle:

```text
moved  function carried (pkg/old_home.py:5 → pkg/new_home.py:4) #…
```

The pairing is an equal `body_xxh3` — the hash of the whole definition's text —
between one removed and one added definition of the same kind. A definition moved
within its file keeps its key and is no change.

A definition renamed — in place or moved too — with its text otherwise intact is one
line as well, old name to new, old place to new, at the new key's handle (#362):

```text
renamed  function weigh_all → sum_weights (pkg/sums.py:1 → pkg/totals.py:1) #…
```

It pairs on the definition's **shape** (`DefDigest::shape`,
`engine/include/engine/index/def_shape.hpp`): the hash of its text with every
whole-identifier occurrence of its own simple name replaced by one marker byte — in
its header, a recursive call, `self.name` / `Type::name`, a constructor named after
its class, a comment or string inside it. Everything else is hashed byte-exact, so:

- a rename that also edited the body or the parameters is **not** a rename: it stays
  `removed` + `added`;
- a trivial body — fewer than `min_shape_bytes` (32) non-whitespace bytes after the
  signature, the name not counted: `pass`, `{}`, `return 0`, a one-line getter — has
  no shape and pairs nothing;
- kinds must match: a function never pairs with a class.

Both pairings are a hash join over the changed definitions, linear in their number.
A hash that two removed or two added definitions share pairs nothing — it cannot say
which went where — and for the shape, definitions already paired as `moved` count
toward that. Pairs are a report only: the two keys, node ids and handles stay
distinct (ADR 0009).

The summary ends `, N moved` and `, N renamed`, each absent when 0; `added` and
`removed` count the unpaired ones. These lines and counts are additive: every other
line keeps its shape. The shape is stored with the facts, so adding it raised the
cache format to 22; an older cache is rebuilt, never read
(`CacheTest.ACacheOfThePreviousFormatIsRebuiltNotMisread`).

## CLI parity

`ulsp explore <query…>`, `ulsp map [focus…] --mode …` and
`ulsp sg <pattern> --lang <id> [paths…]` print the same text through the same answer
functions (`engine/include/engine/mcp/code_tools.hpp`); `search`, `symbol`,
`relations`, `impact` and `path` have their own verbs (slice 14). `ulsp path --k N` prints
this `path` answer, and `ulsp sg`'s `--inside`, `--has`, `--not-inside` and `--not-has`
are `structural_search`'s `rules` (`ulsp sg --rules <file>` is the lint rule file, a
different thing).

## Performance

`engine_mcp_bench <root> [samples]` (an optimised build with tests, after
`ulsp init <root>`) times the tool handlers end to end: argument parsing, query,
rendering, budget. Targets: `relations` / `impact` at depth 5 p99 ≤ 50 ms,
`explore` p99 ≤ 300 ms.

`engine_structural_bench <root> <lang> <ext> <pattern> [inside-rule] [rounds]` (same
build) times `structural_search`'s scan with and without the literal prefilter, and a
rule with one parse per pattern against one parse for all. On this repository,
2026-12-14, perf preset, best of 5:

| Case                                                       | Before  | After  |
| ---------------------------------------------------------- | ------- | ------ |
| `ts_node_child_count($N);` over 636 `.cpp` files (5.1 MiB) | 4065 ms | 152 ms |
| `console.log($$$)` over 299 `.ts` files (1.4 MiB)          | 665 ms  | 139 ms |
| the same, `inside: function $F($$$) { $$$ }` (49 files)    | 259 ms  | 185 ms |

## Adding a tool

One file in `engine/src/mcp/tools/` exporting a `ToolSpec` factory, declared in
`engine/include/engine/mcp/code_tools.hpp` and registered in `mcp::code_tools`
(`engine/src/mcp/code_tools.cpp`) — the registry the `ulsp` binary hands the runner.
`ToolRegistry::add` rejects a bad name, a duplicate, a schema whose `type` is not
`object`, or `_meta` that is not a JSON object, at startup. The tool set is fixed for
the server's life. A new tool name needs an amendment to ADR 0012. Descriptions state
facts, never orders (pinned by
`EngineMcpConformance.DescriptionsAndInstructionsStateFactsNotOrders`).
