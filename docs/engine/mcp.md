# MCP front-end

The agent surface ([ADR 0012](../architecture/decisions/0012-agent-surface-mcp-tools.md)).
Code: `engine/src/mcp/`, over the shared JSON-RPC layer in `engine/src/rpc/` and
`engine/src/transport/`. Run it: `ulsp serve --mcp` (through the shared daemon; `--no-daemon` for one process per session,
[ADR 0013](../architecture/decisions/0013-process-modes-daemon-and-runner.md)). The entry for a
client's configuration: [your own](distribution.md#registering-with-an-agent-or-editor), or one
[for everyone who works on a repository](distribution.md#for-everyone-who-works-on-your-repository).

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
stdout carries only protocol messages; logs go to stderr as JSON lines. A batch holds at most
256 messages: a larger one is answered with one `InvalidRequest` (-32600) that says so, and none of
it runs. A client that asks and does not read its answers is not read either, until it does
([daemon.md](daemon.md#a-client-that-does-not-read)). The process
the client spawned (the shim, or the runner with `--no-daemon`) exits on stdin EOF after
answering what is still in flight, on SIGTERM / SIGINT / SIGHUP, and on parent death
(Linux `PR_SET_PDEATHSIG`; macOS kqueue `NOTE_EXIT`). The shared daemon behind a shim
does not: it ends that session and exits by its own idle rule
([daemon.md](daemon.md)). The other way round, a daemon that goes does not end the session:
the shim [takes it to the next](daemon.md#a-session-outlives-its-daemon).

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
relative to the client's working directory (dz contract #1), as it is. Without one it is
the workspace that directory is in, found once per session as
[the CLI finds it](cli.md#which-repository): a client started in `services/api` asks the
index of the repository, and a `root:` line under `index:` says what the paths are relative to.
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
chunks. Of the files a word stands in, 48 are taken: those that define it, those that have it as a
word of its own, those that have it within a longer one. Which file defines it is asked only when
more than 48 have the word, of the lines a definition could be on, each parsed alone and put to the
queries of the language's plugin (`engine/src/session/demand_scan.cpp`). At most 32 lines a file
and 2,048 a question are, the rarest word first; past that, and for a definition that is none
without the lines around it (PHP, Lua), the file with the shorter path goes first. The frame's
`index:` line says how many files are still pending, and `settle` waits for them.

**While files are pending no answer is `ok` or `not_found`.** What a call finds then is right, but
nobody knows yet that something is not there, or that a list has everything: 0 dependents may be
six. Such an answer is `status: partial` with `retry_after: 1s`, its summary ends in
`(3544 files not indexed yet)`, and its first `next:` is `settle`. A `refused` and a `preview`
keep their status and say the same, and `edit_symbol` takes no definition away on the word of
such an index. One function decides it for every tool (`render::qualify`, called by `run_tool`), and
`tests/engine/mcp/mcp_unfinished_test.cpp` asks every registered tool. Up to 256 changed files are
no backlog: a call takes them in before it answers.

Tool calls never block on indexing for longer than the
deadline (8 s, under dz's 10 s). Past it, a workspace with no snapshot yet answers
`isError` with `retry_after: 2s`; one whose snapshot lacks the call's files is `partial` as above,
and says what it waited for ("cut short: indexing 1 file"), counts the files that
changed on disk and are not in it, and names them when they are ten at most; if time ran out before the
disk was read for this call, its `index:` line says `not reconciled with the disk yet`,
because then nobody has counted. A
`projectPath` that is not a directory is `isError` naming the fix. So is a home directory, the
root of the filesystem or a system directory without a sign that it is a project
([which are](cli.md#which-repository)): a client opened in `~` starts and lists the tools, a call
with a `projectPath` works, and one without is told to name it. Nothing below `~` is read.

**Nothing is loaded before the first call**, with one exception. Clients start their servers in every
directory they are opened in, and most sessions never ask: an index begun at `initialized` would cost
each of them 18 s of CPU and 220 MiB for an hour (django, 3,500 files, 1.2.0), against a first answer
in about a second either way. The exception is a repository that had an index until ulsp was updated
([cache.md](cache.md#after-an-update)): it is used, so the background builds the new one from
`initialized` on.

`search` and `symbol` take `federated: true` (ADR 0015): `search` asks every other
workspace the process has loaded, and what one of them has is found (`status: ok`, the summary
says where), `symbol` adds the uses of the symbol in loaded
workspaces that import this one's package. There is no merged graph: a handle under a
`## workspace <root>` heading is of that workspace and goes with its root as `projectPath`,
and each workspace is paged by itself, with its own `next:` call. They share the one deadline
of the call: a workspace there was no time for is named as not asked, and the answer is
`status: partial`.

## Tool results

Text, never JSON (ADR 0012), inside one frame (gold-standards tools-and-mcp):

```text
status: ok | partial | not_found | refused | preview | applied | error
summary: <one line>
index: epoch 12 · pending 3 files
root: /srv/repo
problem: ulsp.toml: … (fix: …)
retry_after: 1s

<the tool's body>

next: <tool> {<its arguments>}
```

A later version may have another `status`: take one you do not know as `partial`.

The `index:` line carries counts only — a pending path there would read as a
citation to dz's `FILE_REF_RE`. While ulsp itself leaves source out that git tracks, it ends
in ` · 23 tracked source files left out, see status`: a "0 callers" is not about those
([config.md](config.md#what-is-left-out)). `root:` appears only when the client started below
the workspace and named no `projectPath`. `problem:` appears when the workspace does not follow the
disk, and says why and how to fix it: an `ulsp.toml` that was broken under a running daemon leaves
the settings before in force ([config.md](config.md#edited-while-it-is-open)), and the answer is by
those. `retry_after:` appears when there is more to know in a moment, in one of two shapes:
`status: partial` with `retry_after: 1s` (files are pending, or the deadline cut the
answer short), or an `isError` error frame with
`retry_after: 2s` (no snapshot yet: a cold repo or a cache still being read). A
client retries both; neither is an answer.

A file that is indexed and was not parsed, a bundle say ([config.md](config.md#gitindex)), has no symbol,
and that is no answer: `explore`, `symbol` with `file` and `impact` of a change in it say
`was not read: minified, its lines are too long for source`, and `status` lists such files under
`unparsed_files:`, code before data.

A `next:` line is a call to make as it stands, never advice in prose
(`render::Call`, `engine/include/engine/render/text_frame.hpp`). On the command line the same
answer ends in `ulsp ...` commands: the renderer is given the front end's way to write a call
(`render::CallWriter`). One that asks the same
again, for the next page or with `allow_heuristic`, repeats every argument of the call it
answers. When that call had a `projectPath`, so has each `next:`: the same definition has
the same handle in two checkouts, and without it a write would go to the session's own.
A near miss of a write is only ever offered as a preview
(`tests/engine/mcp/mcp_next_test.cpp`).

Errors are the same frame with `status: error`, `cause:`, `fix:` and `retry:` lines, and
`isError: true` (`error_text`, `engine/src/mcp/server.cpp`): a missing index, a bad
argument, a cursor this server did not issue. "Symbol not found" is **not** an
error: it is `not_found` with the nearest names (`indexer::nearest_symbols`: at most one slip in
a name of three to five letters, two in a longer one; what a search finds, when there are none),
and `next:` the same call about the first. When nothing is like it, `next:` is `map`; while files are
still to be read, it is `settle` and then the same question. An indexed file where a symbol is asked for
(`relations` of `src/till.ts`) is said to be one, and `next:` are the calls that take it. A `#handle` that
nothing has is said to be gone, with no name that looks like it. Only an unknown tool name is a
JSON-RPC error (`InvalidParams`, -32602).

A tool declares its arguments once (`mcp::Argument`, `engine/include/engine/mcp/tool_args.hpp`).
The schema in `tools/list`, the check every call goes through before a handler runs, and the
defaults are all that declaration. An unknown name is refused with the nearest right one, a value
out of range with the range. Types are strict: `"yes"` is never `true`. Two liberties the schema
does not mention: `null` is an argument left out, and one string is a list of one.

Every symbol on a line carries its handle (`#a3f9c1`,
[ADR 0009](../architecture/decisions/0009-symbol-key-and-wire-identity.md)), and every tool
accepts a handle wherever it takes a symbol. A handle names one symbol of the index it was
printed from: it has six digits, or as many more as that takes. Edges the resolver did not prove say
so: `(candidate 1 of 3)`, `(heuristic)`, `(name_unique)`, `(synthesized)`.

### Text from the repository

An answer quotes a repository somebody may have written to steer the agent that reads it.
What holds, whatever the repository says (`tests/engine/mcp/mcp_hostile_test.cpp`):

- `status:`, `summary:`, `index:`, `next:` and the error lines at the start of a line are
  ulsp's. A name (a symbol, a route, a test) and an error message are put on one line, their
  control characters as spaces, and a file whose name holds one is not indexed.
- Source is behind a line number, and a diff's behind its margin: neither can close the
  fence around it or begin a line. A control character in it is shown as its picture (`␍` for a
  bare CR, `␛` for an ESC); tabs stay.
- Bytes that are no UTF-8 are shown as U+FFFD.

What does not: ulsp does not judge what a comment, a string or a name says. It is shown as
written, because the reader asked for the source. Treat it as data.

### Size

Answers are flat and capped (`engine/include/engine/render/budget.hpp`). Tiers by
indexed file count: 13k / 18k / 24k chars with 4 / 5 / 8 source files, below 150 /
below 500 / above. `budget_chars` (2k–24k) overrides the chars. The cap holds on the
rendered answer; anything cut is marked (`[truncated: …]`,
`... (truncated: lines A-B not shown) ...`, a "Not shown above" list, a `cursor`).
The body is what gives way: the `next:` lines are never cut, and a list that is paged ends
its page where the cap would have cut it, so every item is on one of the pages
(`tests/engine/mcp/mcp_paging_test.cpp`). More is reached by paging, never by a bigger
answer. Token estimate:
`ceil(bytes / 3.6)`.

### Source

Source is re-read from disk on every answer and checked against the indexed content
hash. A file that drifted is served whole (when it fits) or not at all, never sliced
at stale line numbers. The write tools refuse a drifted file outright, and write
nothing when any file of the edit cannot be replaced, or is read-only. One that turns
out so half way (the disk filled, somebody saved the file) takes the others back with
it: the very files that were there, never over a save that came since, and the answer
says `nothing was written` with the cause. Where one cannot go back either, the answer
is an error that lists it under `written, and not put back`, with the path at which its old file
is kept (`.ulsp-tmp-w*/`, beside it: look what is in it, then remove it), and the same call goes on
from there. So it is with a file that somebody removed after it was written: it is not made again, and its
old one is kept. A rename writes the file with the definition last, so that the old name is
found until all is done. That holds for a process that is killed half way too.

Of the calls that write one workspace, of all sessions of the daemon, one runs at a time
(`WorkspaceHost::writers`): the next one looks at the disk after it, and plans on what it
left. A call that is not at its turn before its time is up has written nothing and says
to ask again. Another process is not kept out: what it saves stops the write as above.

## Tools

Every tool also takes `projectPath`: the repository to answer from, absolute or relative to where
the client started; default the one it started in. Any repository will do, it is loaded on first use
([daemon.md](daemon.md)). Names and defaults are stable (`stability.md`), and
`tests/engine/contract/golden/mcp_tools.json` records them.

| Tool                | Kind  | Arguments (default)                                                                                                                           | Notes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| ------------------- | ----- | --------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `explore`           | read  | `query` (≤ 2000), `max_files` 1–20 and `budget_chars` (by repository size), `dedup` (false)                                                   | the dz-parsed layout below; `_meta: {"anthropic/alwaysLoad": true}`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| `search`            | read  | `query`, `kind`, `lang`, `path`, `limit` ≤ 100 (20), `cursor`, `federated` (false)                                                            | `#handle kind name path:line signature`; [the kinds](../plugins/kinds.md). An unknown `kind` or `lang` is refused with the list: it would read as "no such symbol"                                                                                                                                                                                                                                                                                                                                                                                                 |
| `symbol`            | read  | `handle`, `file`, `include_code` (true), `callee_signatures` (true), `dedup` (false), `federated` (false)                                     | every overload; with only `file`, the outline                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| `relations`         | read  | `handle`, `direction` (callers), `depth` 1–5 (1; tests 3), `limit` ≤ 200 (50), `cursor`, `allow_heuristic` (false)                            | callers / references (every use) / callees / implementations / overrides / tests / imports / importers; certain edges first; a zero as [below](#what-a-zero-says)                                                                                                                                                                                                                                                                                                                                                                                                  |
| `impact`            | read  | `handles[]`, `diff`, `files_ranges[]` (`path[:a[-b]]`), `depth` 1–8 (3), `limit` ≤ 200, `cursor`, `allow_heuristic` (false), `list` (`tests`) | one multi-source reverse walk; risk from fan-in × public API × no test proven; a file among `handles` is all of it, as in `files_ranges`; [the tests](#what-is-known-of-the-tests), proven and possible. `limit` cuts the list only: counts, files, tests and risk are of the whole walk, and on its first page. No `git_range`: reading git needs a subprocess or a git library (ADR 0017); pipe `git diff A..B` into `diff`                                                                                                                                      |
| `path`              | read  | `from`, `to`, `max_hops` 1–12 (6), `k` 1–5 (1), `allow_heuristic` (false)                                                                     | the edge and provenance of every hop, and the line where it uses the next. `k` > 1: alternatives, below                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| `map`               | read  | `mode` (repo_map) / architecture / file_tree / unreferenced, `focus[]`, `budget_chars`                                                        | repo_map: personalised PageRank (focus, else the session's focus history, else an ingested profile's hottest definitions), binary-searched to fit; architecture, by certain edges alone: communities, hubs, import cycles, layer violations, docs drift; unreferenced: nothing uses them, by edges or by name (exports, entrypoints, tests and what a decorator may hand to a framework skipped; the rest counted as left out)                                                                                                                                     |
| `structural_search` | read  | `pattern`, `lang`, `paths[]`, `limit` ≤ 500 (50), `rules` (`inside`, `has`, `not: {inside, has}`)                                             | `$X` one node (a repeated name binds equal text), `$$$` any run; answers the generated tree-sitter query too. `rules`: below. Rewrites and lint rule files: `ulsp sg --rewrite` / `--rules` ([cli.md](cli.md))                                                                                                                                                                                                                                                                                                                                                     |
| `status`            | read  | `projectPath`: only that repository (every one served)                                                                                        | version, uptime, mode, RSS; per workspace: state, cache role, files done/pending, epoch, edges, files/symbols/parse errors/unparsed/failed (those that are not 0) and tier per language, failed files, `unparsed_files:` with why, `unreadable_paths:` with why, watcher (`native, ok` or `native, degraded` plus a `watch_problem:` line naming the reason and fix), skipped files by reason (size, binary, symlink, unreadable), `left_out:` what ulsp left out by name or `.gitattributes`, with its tracked files and the `ulsp.toml` line that brings it back |
| `settle`            | read  | `epoch`, `timeout_ms` ≤ 8000 (5000)                                                                                                           | new epoch, changed files, files that gained or lost parse errors                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| `edit_symbol`       | write | `handle`, `op` (replace_body / replace_signature / insert_before / insert_after / delete), `text`, `keep[]`, `apply` (false)                  | preview diff; apply writes atomically. Refused: new parse errors, a drifted file, an ambiguous name, [uses left behind](#writes-that-cannot-be-proven), [harm to another definition](#an-edit-changes-one-definition)                                                                                                                                                                                                                                                                                                                                              |
| `rename`            | write | `handle`, `new_name`, `allow_heuristic` (false), `keep[]`, `apply` (false)                                                                    | proven sites only; refuses and lists the others, and what else has the new name: [below](#writes-that-cannot-be-proven). A path as `handle` moves the file or directory to the path `new_name`: [below](#moving-a-file)                                                                                                                                                                                                                                                                                                                                            |
| `changes_since`     | read  | `epoch` (from any answer's `index:` line), `until`, `cursor`                                                                                  | per definition: added / removed / signature / body since that epoch, keyed by symbol key, and `moved` / `renamed` (below); the host keeps the tail of complete epochs (restarts on reload); `not_found` past it                                                                                                                                                                                                                                                                                                                                                    |
| `trace_to_symbols`  | read  | `trace` (≤ 200 000 characters)                                                                                                                | Python, JS/TS, Go, Rust, Java, sanitizer and compiler frames; each in-workspace frame's enclosing definition, handle and callers; library frames counted                                                                                                                                                                                                                                                                                                                                                                                                           |

`status` has all of that for the session's own repository, and for each that a call of the session has
named. Of any other that the daemon serves it has a line: state, files, pending, epoch, memory, and what is
wrong with it. `projectPath` has all of one, `ulsp daemon status` of each.

The write tools are separate tools (`readOnlyHint: false`, `destructiveHint: true`);
preview and apply print the same diff; every call writes one `audit` line to the
cache directory's log (`tool=… target=… apply=… result=…`).

**With `apply: true` the disk is asked, not the watcher alone**
([how, and what it costs](filesystem-changes.md#a-call-that-writes-asks-the-disk)): the edit is planned
on every file as it is, one saved a moment ago too. When that is not what the preview of the same call
showed in this session, nothing is written: the answer is `refused` with the diff as it is now, and the
same call then writes it. What was shown is the edits, where they are, and the files they are in: one of
those saved since makes it another plan, by a decorator above the method or a line further down too.
Another use listed, a save of any other file or a longer `keep` do not. A preview holds for the session: the
same call made again after its write is shown again before it writes a second time. A call that its client
cancelled before it began to write writes nothing, and nobody was shown its preview. An `apply` that never
had a preview writes what it plans, but for one that names its symbol
[by the end of a longer name](#naming-a-symbol): that is shown first. In a session that
[another daemon began](daemon.md#a-session-outlives-its-daemon) nobody knows which had one, and each is.

A C or C++ function, or a C++ class, declared in a header and defined once is one symbol to
`relations`, `impact`, `explore`, `path`, `trace_to_symbols` and `rename`
([ADR 0020](../architecture/decisions/0020-one-cpp-function-several-declarations.md)):
either handle lists every caller, each once. `path` shows the step from the
declaration to the definition as a `defines` edge.

### Naming files

`paths` of `structural_search`, `path` of `search` and `focus` of `map` name files and
directories (`indexer::PathScope`), relative to the workspace's root or absolute. `./src/` is
`src`, and `src` is not `srcfoo/`. One with no indexed file is an error: "0 matches" there would
read as "the code has none". With `federated: true` it is no error: another repository may have it.

What these arguments leave out is left out before anything is ranked or cut, so the total
`search` gives is of what matches them: every symbol by its name, and beside those the 200 best
that only their path or their comment matches. A `structural_search` that says
`297 matches listed` had no room for more: narrow it with `paths`.

A frame of `trace_to_symbols` and `ulsp trace` has the path the program was started by. When it
leads into the workspace by symbolic links (`/tmp` and `/var` on macOS, a linked checkout) it is of
that file and no namesake, also when the file is gone; on Windows links are not followed for it.

A frame's line is one of the text that ran. Where the trace also names the function (`in open`, `at
Desk.open (..)`, Go's and Rust's line above) and another one is at the line now, the function it names
is answered for, and `not the text that ran:` says what is at the line. So does a line behind the last
of the file. A name that no definition of the file has is told as `the trace says ..`; not of a
JavaScript frame, where V8 makes names up (`_onTimeout`). Of two classes of the file that have the
name, the one that the trace names is meant; not in JavaScript, where that is the class of the object. A
`get_Total` of .NET is the method of that name where the class has one, and else the property `Total`.

A file that the question of `explore` names is found however it is written (`./src//till.py`, an
absolute path). One that is not in the index is answered for first: `` `secrets/key.py` is not
indexed: git ignores `secrets/` (.gitignore) ``, or that there is no such file, that `ulsp.toml` or
`.gitattributes` leaves it out, its size, that no plugin reads its language, that it is a link. Where
the question names nothing else that is here the status is `not_found`, and nothing is shown of
definitions whose names are like the words of the path. No text of such a file is ever shown.

### Naming a symbol

Wherever a tool takes a `handle` it also takes a name, best fit first
(`indexer::resolve_symbol`):

| Spec                                         | Names                                                                   |
| -------------------------------------------- | ----------------------------------------------------------------------- |
| `#a3f9c1`                                    | the symbol with that handle                                             |
| `find`                                       | every definition of the name (another case only when none has this one) |
| `App.Repo.find`, `App::Repo#find`            | the definition of that qualified name, in any language's spelling       |
| `Repo.find`, `Color::Red`                    | the one whose qualified name ends so                                    |
| `store.New`, `app.Repo`, `crate::store::New` | the one in that module, or in a file of that package or directory       |
| `app/repo.py:Repo`, `repo.py:Repo`           | any of these, in the file or files whose path ends so                   |

A call that writes takes `find` as it is spelled, or a handle. Another case or other separators name
nothing there: the answer is `not_found` with what is near, and offers a preview of that. A delete of
`load` that is sent twice would else go on to `Load`. And for a delete a qualified name has
to be the full one, or a handle: `Shop.load` does not go on to `App.Shop.load`, which the answer offers. A
file before it narrows the search and allows no shorter name. Any other write takes it, and says so before
it writes: an `apply` that had no preview is `refused` with the diff and `"Shop.load" is taken for
App.Shop.load, and so shown first`, and the same call then writes. `load` alone is no shorter name.

In Ruby the separator before the last name says whose method is meant, as its documentation does:
`Publish.call` and `Publish::call` the class's own, `Publish#call` an instance's. Where a class has
only the other one, that one is answered for, and the answer says so first: `"Publish#latest" names
no method of an instance; this is the class's own, Publish.latest`. A write asks instead. Every other
language's names are found whichever separator is typed ([`receivers.instance_separator`](../plugins/authoring.md#receivers)).

In Elixir and Erlang how many arguments a function takes is part of its name, and may be asked for:
`Path.join/2`. Where `Path.join` names several, the answer says so first and which it is about:
`"Path.join" names Path.join/2 and Path.join/1; this is about Path.join/2`.

Several symbols that fit alike, and a tool whose question is about one:

- **One is the program's, the others are not** (`indexer::meant_symbol`): `symbol`, `relations`
  and `path` answer about that one. The answer opens with `"find" names 3 symbols; this is about
  the only one outside tests, and not about:` and the others with their handles; that of
  `relations` has it after the list. Passed over is
  what is in a test's file or in a module that has a test (Rust's `mod tests`), a heading, and a key
  of a data file. Where the one left is vendored or generated it is not taken: the helper is then
  what this repository wrote.
- **Otherwise it answers for none.** It is `status: refused` with `"find" names 3 symbols, and this
  is about one: ask again with its handle`, a line for each with its handle and how often it is
  used, the program's first, and the same call for the first three as `next:`. The answer about the
  best ranked one would read as the answer about the one that was meant.
- `edit_symbol` and `rename` write: they always ask, for a test's helper too, and `edit_symbol`
  for the place in a container that several files open.
- `impact` is about a set of changes: it starts from every one and says `every one is taken as
  changed`. One too many is seen in the answer, a missed one is not.
- A handle that a later symbol came to share is refused: whoever gave it had chosen.

One symbol can have several definitions (`indexer::named_symbols`): the overloads of a name
in one file, a C or C++ declaration and its definition, a type and its constructor. `symbol`
shows them all, and `path` looks for a route from any of them to any of the others;
`relations` answers for the first and ends with
`"find" also names 1 other symbol, not answered for here:`; the write tools ask which.

**A container that several files open** is one symbol too: a Ruby class or module, a C++, C#, PHP
or Scala namespace, a protobuf package, a C# `partial` type, Kotlin's `expect` and `actual`, an
Objective-C class and its categories, what TypeScript merges. The answer opens with `class
Shop::Till, opened in 3 places:` and the places with their handles, the first 20 and how many more
there are, and is about them all: `relations` lists a user once, whichever place its edge leads to,
and to `impact` it is one changed symbol that starts from each. So is a type of which a diff or a
range changes one place; a module is not, for each file of a library opens it, and who names it
depends on none that changed.
A handle, or `path:Shop::Till`, is of one place: `symbol` shows the source of that one, a write
changes that one, and who uses the class is told of all of it. Two definitions are one container
(`engine/src/index/reopened.hpp`) when all of this holds, and else the asker is asked:

- They have one full name and one kind, and the plugin of the language says that such a kind may
  be opened again, or each part says that it is one ([`reopened`](../plugins/authoring.md#reopened)).
- Files share that name. A TypeScript `interface Props` of two modules is two; of two scripts, or
  in `declare global`, one. Kotlin's have one `package`.
- One package has both: the nearest `Gemfile`, `package.json`, `*.csproj` ... above each is the
  same file. Two apps of a monorepo that each have a `Shop::Till` are two symbols, and so are the
  code of this repository and what it vendors.
- In Ruby, no two of them define a method of one name or name two bases: those are two scripts'
  classes. A test's fake that replaces what the class defines is passed over like any helper.

### Who a caller is

One function says it (`engine/include/engine/index/callers.hpp`), for every answer that
names or counts callers, `affected` and the LSP's call hierarchy included. What makes an
instance is one: `new Till(3)` calls the class, and its constructor, which it never
names. A constructor (`__init__`, `initialize`, `constructor`, `Till.Till`: the plugin
says which, `receivers.constructors`) therefore has the callers of its class, whichever of
its overloads each of them runs, and those of every subclass that declares none of its own.

A method that overrides or implements another (an `overrides` edge, [analysis](../analysis/README.md#what-overrides-what))
has the callers of that one too, as guesses: `port.step()` names the interface's method and may
run any that implements it. They are uncertain: listed where nothing is proven, with that as the
reason, else counted, and followed with `allow_heuristic`.
The other way round the edge is certain: `impact` of `Port.step` reaches `Fake.step` and who
calls that, and `impact` of `Fake.step` says `overrides Port.step (…): a call of that may run
this one`. `relations` with `overrides` lists both, `overrides` and `overridden_by`.

### One use, several definitions

A call of an overloaded function can mean any of its definitions: a C++ method and its `const`
twin, the overload signatures of a TypeScript function, the clauses of an Elixir one. Where the
resolver proved that it means one of them and nothing else, and the question is about them all, the
use is proven whichever it means:

```text
dependents (1 certain; depth ≤ 3):
  1 calls  function readCell (row.cpp:5) #77f3b0 (any of its 2)
any of its N: the use can mean N definitions, and each of them is changed or depends on the change, so it is proven whichever it means
```

`impact` of a name starts from every definition it has, and of a diff from those it touches: one
twin changed alone leaves the call a guess. So does a set that is only what the index knows of a
name: a library may have another `Client`
([ADR 0010](../architecture/decisions/0010-uncertain-resolution-candidate-edges.md#amendment-2026-12-25-closed-sets)).

A diff is held against the text that was indexed by the lines it has, for its numbers may be those of
another text: `impact` finds the changed definitions after the edit, before it (a patch that is not
applied, an index that is behind), and by the one place where a hunk's lines stand when its numbers
are wrong. Where they stand nowhere, or in several places, or the lines that go stand in one and those
that come in another (a diff without context, of old numbers), which definition changed is not known.
Every one of the file is then taken as changed: the summary has `the diff does not fit 1 file`, and a
line under `changed` names it.

A diff that was cut in a hunk, by an output limit or a `| head`, has fewer lines than its header
counts, and one that was cut in the head of a file has no hunk of it. What is there is judged, the
summary ends in `the diff is cut short`, and the answer is `partial` without a `retry_after`: the whole
diff is what brings the rest. `list: "tests"` is every test file, for what else changed is not known.
One cut stays unseen: a diff that ends with a whole
line, at most three lines of context short, where the file has blank lines there. It reads as one whose
last blank lines were stripped, as editors and mail do.

What a diff renames or deletes is no symbol of the index any more, which is of the text after it, and
no edge leads there. `impact` reads the text before the diff for it (`engine/include/engine/index/gone.hpp`)
and lists it apart, with where code still writes the name:

```text
gone (1):
- function Delta (till/till.go:7 before the diff), still written at till/delta_test.go:5
```

Those places are uncertain dependents, and the tests among them possible ones: a name is all that ties
them to it. `list: "tests"` has them too.

It says no more than was looked at. Of a definition with no such place no use `was found`, and where
the deadline ended the search `in the files that there was time for`: the answer is `partial`, and
`list: "tests"` is every test file. A file that the diff only moves has its definitions still: one is
listed where code asks for it by the old path or package, with `in app/desk.py now`. Of a diff that does
not fit its file only the lines of the hunks are known. Where they do not show what a method was in and
the file has another of the name, it `may be gone`, as one does that came to another class; and where
they do not parse without the class around them (a method of TypeScript) nothing is said of it. An
overload that went while another of its name stays `may be gone` too, with everybody who calls the name:
a call that meant it means the other since, or fails. In TypeScript, where all the signatures are one
function, that is a change of the function.

### What a zero says

An edge is a use the index recorded and resolved. "0 callers" is therefore a claim about
the index, and every answer that makes one says what of the code it leaves open: the
**unexplained uses** of the name, every whole-word occurrence in the indexed files that is
no reference the index lists, no other definition or proven use of one, no comment, no
local variable and no name from outside the workspace
(`engine/include/engine/index/name_uses.hpp`). One wording, in `relations` (`callers`,
`references`, `tests`), `explore`, `symbol`, `impact` and `trace_to_symbols`:

```text
unexplained: 3 uses of the name: app/a.py:3, app/b.py:9, app/c.py:4
unexplained: 2 imports under another name: src/app.js:1, src/boot.js:1
unexplained: none found in the indexed files
unexplained: none, but 1 import or export of it: src/index.ts:1
unexplained: none found in the indexed files of erb, html, ruby and yaml
unexplained: none, but 1 string spells the name: app/conf.py:1
unexplained: unknown, the deadline stopped the search for the name: 312 files were not read
unexplained: unknown, the search for the name ended at its limit, with files left
unexplained: at least 1 use of the name: app/a.py:3; the deadline stopped the search for the name: 312 files were not read
unexplained: 4 users of Port.step (src/port.ts:3), which it overrides, may call it
unexplained: 1 user of Door.swing (src/door.ts:1), which it overrides by its shape, may call it
unexplained: it overrides a method that is not indexed, and may be called through that
unexplained: none found in the indexed files; not read, and may use the name: web/app.js (minified, its lines are too long for source)
```

TypeScript takes whatever has the members of a type, and so does a `Protocol` of Python: a class that
has them all, and says nothing of it, may be called through that type (`by its shape`).

A module whose name is a path is looked for by the last part of it too, and each place is told in one
of these lists: `Braces.open(1)` below `alias Shop.Desk.{Braces, Till}` and `Desk.Braces.open(1)`
below `alias Shop.Desk` are proven users of Elixir's `Shop.Desk.Braces`, with their lines, and each
statement that names it is an `import of it`. Where no edge can say it, the place is unexplained: a
type of a `@spec`, an item of a list, a route in a `scope "/", Shop.Desk`, and a `Braces` that the
`quote` of a macro here may have bound, or the module of a template. What a name of a module means is
read in one place, for the answers and for `rename` (`engine/src/index/module_meanings.hpp`).
Clojure's `[shop.desk [braces :as b]]` is unexplained as well, and so is a namespace of PHP, C# or
Scala that code names by its end (`Desk\Till` below `use Shop\Desk`).

What a file that was not read means by the name nobody says: one that was not parsed is told of where
its text has the name, and source over the size limit, which is in no index, too. `map` leaves out of
`unreferenced` what such a file may use, and while a path cannot be read all that another file can
name; a rename names those it leaves as they are. `affected`
lists a test that was not parsed. One over the size limit it cannot list, for the index does not have
it: it names the file, and ends with exit 1 for a pipeline to run every test.

A list ends at a limit (`at least 20 uses of the name`), and one that is empty because what it had
is among the guesses is `unknown`, never `none`. `direction: tests` looks through the test files
alone, so the uses of the program do not fill it.

A name is looked for where its language is written, and in what else can use one: a page and the
helpers of Ruby use a script's (`onclick="go()"`, Stimulus' `click->chat#send`), a page and a YAML
file a Ruby program's (`{{ total }}`, `class: SweepJob`). Where the workspace has files of other
languages too, a "none" names those that were read, and says nothing of the others. Ruby's
`total=` is looked for as `total` as well: `till.total = 1` and `update(total: 1)` are uses,
`permit(:total)` a string. A word of `%i[open shut]` is a symbol, one of `%w[open shut]` a string,
whatever signs the list stands between.

An import of the name is no line of its own where a proven edge from the same file is: that use
tells of it. An Elixir module is told of by each `alias`, `import`, `require` and `use` of it all the
same, for what stands below writes the name that the statement gives. One that takes the symbol from the file that declares it, or from one that hands it on,
is no unexplained use and is told as `1 import or export of it`: `export { open } from './a'`,
`from .a import open` in an `__init__.py` and the name in its `__all__`, `pub use a::{Open, Shut}`,
`use super::Open` in a `mod tests` of the file itself, `import Shop.Till, only: [open: 1]`. It goes
by the definition, not by the file: of a `make` beside a `Button.make`, `import { make }` takes the
first alone.
What a file hands on whole counts too (`export * from './a'`, `from .a import *`, but for a
`_name`, which Python hands on for an `__all__` alone). An import that may take it from somewhere
else is listed as unexplained, also where its module, or one behind a file that hands on, is a file
the index has not (`./gen/till`, which git ignores), and where it takes another of the name with it
(`import com.shop.total` of two `total`). One that takes another alone is no use and not told of.
`rename` and `edit_symbol` go by every import.

Asked again in the session, the search goes on where the deadline stopped it: the files judged
are not judged again. A `rename` whose time went into the search is `refused` and says so; the
same call again goes on. With `allow_heuristic`, where what is renamed with the symbol has uses of its own
to look for, each round reads the files that define the name, and all files once no more are found. So does
`map` with `mode: unreferenced`, which looks for the names of all
that no edge reaches in one reading of the files. Until the last file is read none of them is
proven unused, so a cut answer lists none and says `unfinished: 2765 of 3515 definitions no edge
reaches are not decided yet`, never "0 definitions", with the same call as its `next:`.

One caller proven says as little of a second. So the line stands beside proven users too, and a
list that is whole says that it is, or it is read as a part of one and searched for again:

- `relations` reads every file, for one hop. Deeper it says `unexplained: not looked for past one
  hop`.
- `explore` ends the uses of each symbol a query names with it, and parses 1 MiB of files for
  them all: [below](#explore-layout-a-public-contract-adr-0012).
- `symbol` and `trace_to_symbols` parse 64 KiB. They leave the line out when there is nothing to
  say.
- `impact` looks in test files alone ([below](#what-is-known-of-the-tests)), for it answers in the
  time of a few reads of the index: ``unexplained: looked for in tests alone, for 3 changed names:
  `relations` lists the other uses no edge explains``.

`explore` is about more than a zero. Its blast-radius line stops at four uses (`at least 4 uses`).
What is past what it parses it names, and calls no zero:

```text
unexplained: unknown, 12 files that may use the name were not read: `relations` reads all
unexplained: at least 1 use of the name: app/a.py:3; 12 files that may use the name were not read: `relations` reads all
```

What was read of a file is known until the file changes, and costs the next question nothing of
that: `explore` asked again gets to the files it left, and after `relations` of a symbol it leaves none for that one.

What only may use it stands under the zero, marked, twenty in an answer
([ADR 0010](../architecture/decisions/0010-uncertain-resolution-candidate-edges.md#amendment-2026-12-24)):

```text
uncertain (1, none proven):
- calls_candidate function guess (pkg/a.py:12) #1f0c2a (candidate 1 of 2)
unexplained: 1 use of the name: app/b.py:9
```

The last line is about what is not listed: when it finds nothing it says `unexplained: no other
use found in the indexed files`. `relations` pages the guesses as its list, one hop away, unless
`allow_heuristic` asks for more. Beside a proven caller they are a number. A guess that is no call
(`on(x.fetch)`) is no caller either: `relations` and `explore` say `+1 uncertain other use`, and
`references` lists it. The `tests` edge of a test named after the symbol is not in that number.

Every answer has one order: what is proven, what may be, what no edge explains; and each place
once: one with a guessed edge is not unexplained. A list ends early enough to leave room for the
lines after it. `impact` has the dependents before the tests and the files, and each of those has
its share of the answer: what does not fit is counted, with the call that has it. More than 20
dependents are by file, each path once: first how many each file has, then
`  1 calls  function go :12 #…` under the path and that count. More than 20 lines of `relations` are
written so as well; its places are by file at any length.

`relations` ends the line of a user with where the use is, `at line 9` or `at lines 9, 14`, in the
user's file; for `callees`, `at line 9 of the subject`. A name written twice on one line is one
place: `app/a.py:3 (2 uses)`. A function that is proven to call `till().open()` may write
`other().open()` as well: `at line 9; uncertain at line 10`. The edge is proven by line 9 alone.

In a file whose extraction failed, or that takes over 2 s of processor time to judge, every
place that spells the name is unexplained.

An import can give a definition a name of its own: `import make from './store'` of an
`export default function createStore`, `const make = require('./store')` of
`module.exports = createStore`, Lua's `local make = require("store")`. Nothing there spells
`createStore`, so the import itself is listed. `edit_symbol` refuses a delete for it, and
`rename` leaves it as it is and says so. Elsewhere the statement that gives a new name
spells the old one, and the search finds it.

A string is no use, but a framework may look the name up by it, or run it: `"run"`,
`"app.tasks.run"`, and where the string is a program (it has a `;`, `=` or brace near the name, or
is a call) a name that no sentence has by chance, `liveCounts` or `live_counts`. "None found" is
the strongest: each place that spells the name was read and is something else, and no file
left closed has it (a stat shows that it is still the one whose words were indexed). It is not
about the source that a rule leaves out of the index: the `index:` line counts that. `map` with
`mode: unreferenced` lists only definitions that earn it, and none of a document: an
example in Markdown is there to be read. A type's own blocks (`impl Till {}`, `extension Till {}`)
name it and do not use it: `relations` lists them, `unreferenced` has a type with nothing else, and
`impact` tells of the one in another file alone. It is still a reading of the
code, not a proof. **What code runs without its name has no such zero**: `a == b` runs an
`operator==`, the end of a scope a destructor, `till[0]` Python's `__getitem__`. Which one is not worked
out, so the answer says that nothing looked for it, `unreferenced` leaves it out and `rename` refuses.
So it is with what starts a program or runs when a module is loaded: `main`, Go's `init`.
A receiver is ruled out only by a type that is known all the way, never
by a wrapper (`Arc<Cart>`), a type parameter, an alias or a base from outside. Outside its
type a `private` member of Java, C#, Kotlin or TypeScript has no use, but for what
TypeScript casts to `any`. A name built at run time and a caller outside the workspace stay invisible.

A place is ruled out by what is proven of that place: that the directory differs, that an import or a
type is called as the variable before it, or that a definition stands in a function says nothing
where the language goes by something else. Four uses are still taken for another's, and a "none found"
does not know them: a keyword that Python gives to a function which hands it on
(`TillFactory(cash=2)`, `make_till(cash=2)`), a bare name in a block of Ruby that runs on another
object, or behind Scala's `import till._`, where the class around it has a member of the name, and a
field in the options of a `.proto`.

### Writes that cannot be proven

`rename` edits the definition and the references the resolver proved, each read in the
text first: an edge speaks for a whole function, so `json.load` beside `io.load` is told
apart by what stands before it. A shorthand is written as a pair, `{ run }` as
`{ run: start }`, so the object keeps its key. A type takes along what other definitions
call the same: its constructors in Java, C#, Dart and C++, its destructor, and the type
before a C++ member that stands outside it (`int Gate::run() {}`). A handle of one of them
renames the type: none is renamed alone. In Go it takes along the field that each struct has which
embeds it, `Meta:` in `api.Pod{..}` and `pod.Meta`. An import statement that is proven to take the symbol is
written too, also where its file only hands the name on: `export { open as start } from './a'`
keeps `start`. So does a name that a module chose and that is spelled as the symbol's:
`export { start as open }`, or `pub use a::start as open;`, stays, and with it the imports and calls
of who has it from there. A default export has no name, so `export { default as open }` is written.

**Two of one name.** Two modules may each have a `Till.undock`, and one class a field, a static
method or an overload beside the method. `till.undock()` is of the `Till` that is renamed where the
name `Till` is proven to mean that one in this file, and it has nothing else called `undock`; where
the resolver does not tell, it is listed (`engine/src/index/name_owners.cpp`). It tells a field from
a method in Java, Kotlin, PHP and Rust, where `this.undock` is the one and `this.undock()` the
other. PHP's constant `kind` and property `$kind` of one class are two as well: `self::kind` reads
the one, `$this->kind` the other. Whatever found a place, one that is proven to mean a definition
which stays is not written, `allow_heuristic` or not: the answer lists it under `left as they are,
proven to mean another symbol of the name` (`engine/src/index/proven_elsewhere.hpp`).

**A method that is given from outside** is a definition of its own, and runs where the one of the type
would: `till.open = () => 1` and `Till.prototype.open = ..` of a script, Lua's `function till.open()`,
Ruby's `def till.open`, and a `def open` in `class << till`, `Class.new(Till) do`, `Till.class_eval do`
or `refine Till do`, or `def self.open` in the second and the third. No edge ties the two. So it is listed as unexplained where what it is given to may
be of the type, `allow_heuristic` renames it too, and `op: delete` stops at it. One that another type is
given, or a table or an object that is written out (`const kit = {}`), is not
(`engine/src/index/name_given.hpp`).

**A class that fits a type by its shape** says nothing of it: `class Job { run() {} }` is given where an
`interface Runs { run(): void }` of TypeScript is wanted, or a `Protocol` of Python. Where the class has
each member of the type, and something calls the method through that, a rename of either method lists
where the other is declared, and `allow_heuristic` renames both. So it is with a hook that need not be there,
`run?(): void`; a field of a table of options, `name?: string`, is not asked about, for any class with a
`name` fits that. A class that fits another class, or whose
base is not here, is not asked about: `relations` says so of it (`engine/src/index/shape_kin.hpp`).

**PHP takes `OPEN()` for `open()`**, and `new TILL` for a `Till`: a function, a class or a method that is
spelled in another case is a use all the same. A rename and `op: delete` list each such place as
unexplained, and `allow_heuristic` writes it, where the receiver, the namespace or the `use` of the file
does not say that it is another. So is `$x->OPEN()` of a `$x` that nobody tells the type of, also where
another class has a method that is called exactly so (`engine/src/index/other_case.hpp`).

**A module of Elixir** is called `Shop.Desk.Till`, and `alias Shop.Desk.Till` binds `Till`, for that
is what the name ends in. So a rename to `Shop.Desk.One` writes `One.open(1)` below the statement as
well, and `%One{}`, `[One]`, `<One.card />` in a `~H`, `Desk.One` below `alias Shop.Desk`, `{Low,
One}` in braces and `get "/", One, :open` in a `scope "/", Shop.Desk`, up to an `alias: false`. A name that `as:` gives stays.
`new_name` is the whole name of a module whose statement says its whole name: `One` takes it out of
`Shop.Desk`, and the answer says so. The modules that stand in it go along; `Shop.Desk.Till.Far` with
a `defmodule` of its own keeps its name, also below one that goes along. `apply` is refused, with each place listed

- as unproven, which `allow_heuristic` writes: where the last `alias` of the name may be of another part
  of the block, of the `do` of an `else`; where a macro's `quote` has the `alias` (there, and in a file
  that has `use`, `import` or `require` of that module, or of one that leads to it); in a template of its
  own file, whose aliases are those of the module that has it; and `Shop.Desk.Till.Row` that no
  `defmodule` here says, where `Till` runs macros that may make it;
- as `named there in another spelling`, which only `keep` passes: `{Low, Till}` when Till leaves their
  parent, `__MODULE__.Till` in a `quote`, `Till.Far` and `__MODULE__.Far` of a module that keeps its
  name;
- where the new name `is something else there too`: the rule of every language, below.

A method of Ruby and a function of Elixir that ends in `?` or `!` takes a `new_name` with either, or
with none. One that has none gets none.

A namespace of PHP, C# or Scala is named by its end as well, `Desk\Till` below `use Shop\Desk` and
`Desk.Till` inside `namespace Shop`, and Clojure's `shop.desk.till` by `[shop.desk [till]]`. No edit
is made of those: they are listed as another spelling (`engine/src/index/name_modules.cpp`).

In JavaScript, TypeScript and Lua who imports a file calls a function by the key of what the file
hands out (`module.exports = { run }`, `exports.run = run`, `export default { run }`, `const api =
{ run }; module.exports = api`, Lua's `M.run = run; return M`), which is a name of its own. It goes
along, `{ start }`, exactly when a use through that file is written with it (`m.run()`). When nothing
here takes it, it stays, `{ run: start }`, for a framework or a library's user may: the answer lists
such an `exports.run`. A key that is the definition itself (`exports.run = () => {}`, Lua's
`function M.run()`) is renamed as one, and with it each `exports.run()` in the file. A file that hands the function out in no way known (`expose(module, { run })`)
does not prove the uses of its importers: they are listed, and `apply` is refused without
`allow_heuristic` (`engine/src/index/handed_out.cpp`).

A method is renamed with what it overrides and what overrides it (`overrides` edges), which the
answer lists as `renamed with it`. So is what an object has one of whichever of its classes gives it
(`engine/src/index/name_kin.hpp`): an attribute, constant or class in the body of a Python class and of
one built on it, or that `self.x = 1` makes there; a PHP property or constant that is not private; the
method of an enum that the body of a Java or Kotlin constant gives anew; and in C and C++ the
declaration of a header with each code of it that includes that header (`index/code_halves.hpp`),
where two programs or platforms have one and so nothing joins them. A base that is not indexed and may declare the method stops the
rename and is named: a library calls it by the name it has there. That is any such base of a class
in the family, but for a `private` or a compiled language's `static` method, and in Kotlin and for
a C# class only where the method says `override`. `allow_heuristic: true` is how to say that the
base declares no such method; `keep` is about places and says nothing of it.

**The file of a public class of Java goes along**: `Till.java` is `Chest.java` once the class is a `Chest`,
for no compiler takes it otherwise. The diff has it as `rename from` and `rename to`, it is written as a
file that is moved ([below](#moving-a-file)), and where something is by that name already nothing is
written at all. A class that is not public, or stands in another, leaves its file as it is: a build that
gives javac every file finds it, and one that has it look in `-sourcepath` does not. What an
autoloader finds by its file, a model of Rails or a class of PHP that its file is called after, is said:
`rename app/models/customer.rb in the same change` (`engine/src/mcp/tools/rename_own_file.hpp`).

**The file of a module of Rust goes along** in the same way: `mod title;` finds `title.rs` by its name
(`engine/src/index/module_file.hpp`). Where more would have to move, `title/mod.rs` or a folder `title/`, where another `mod`
declares the same file, by its name or by a `#[path]`, or where its file is not indexed, `apply` is refused:
nothing compiles before the rest is done too. The answer names the file, and the line of the definition in
`keep` says that you do that: then the names are written and no file moves. An editor's rename moves no
file and is refused for such a module. One with `#[path]` keeps its file. Each path that goes through the
module is written, `title::text()`, `crate::title::Row`, for the tree of modules says which one it is.

**A name that the language gives** is not renamed, whatever is allowed, by `rename` or in an editor,
where `prepareRename` says so already: by another one nothing would run the definition
(`engine/include/engine/index/fixed_names.hpp`). The answer says what can be renamed instead:

- a constructor's, `constructor` of a class, `__construct`, `__init__`, `initialize`, `init` in Swift: the
  type, whose handle it gives. One that is called as its type (Java, C#, Dart, C++) is renamed with it;
- what starts a program: `main` where the language means that one, by what it takes and gives. It is
  outside every type in C, C++, Objective-C, Dart, Zig and Elm, in `package main` in Go, in Haskell's
  module `Main`, outside every module and without a parameter in Rust, `pub` or not,
  `main(Array<String>)` or `main()` outside every type or with `@JvmStatic` in Kotlin, `void
  main(String[])` or `void main()` that is not `private` in Java, `main(Array[String])` in Scala, a
  static `Main(string[])` or `Main()` in C#, in Swift the static `main()` of a type with `@main` or of
  an `extension`;
- what the language runs by itself: an operator, a destructor, Python's `__str__`, Go's `init`,
  Objective-C's `dealloc`, `+load` and `+initialize`, Perl's `import` and `DESTROY`, Elixir's
  `__using__`, Julia's `__init__`, GDScript's `_init`.

A method that merely is called `init` in Python or `main` in Ruby is an ordinary one. `edit_symbol`
that takes such a name away says that no use in its list does not mean unused.

**A name that a library calls** though the type names no base for it is asked about as a base that is
not indexed is, and an editor refuses it: `toString()`, `equals(Object)`, `hashCode()`, `clone()` and
`finalize()` of Java, `toString`, `hashCode` and `noSuchMethod` of Dart, and in Go `String() string`
(`fmt.Stringer`), `GoString`, `Error() string` and the `Unwrap` beside it, `MarshalJSON`,
`UnmarshalJSON`, `MarshalText`, `UnmarshalText`, and `Len`, `Less` and `Swap` of a type that has all
three (`sort.Interface`). The plugin has the list (`receivers.contracts`).

**What stands before the name** says whose it is, and is read past the comments between the two and
out of no string (`engine/src/index/code_before.hpp`). `super.open()`, C#'s `base`, PHP's `parent::` and
Perl's `SUPER::` are of what the type around them is built on, and of a trait or a mixin that is called
nobody says what that is: a question. A method that a type has from outside it (C#'s `this IServices
services`, `extension` of Swift and Scala) is a question on every value whose type may be, or be built on,
the type it is written on: where that is a library's, on each value of a library's type.

**The new name may make something else of the definition** (`indexer::new_name`), and is refused for that,
by `rename` and by an editor:

- a word that the language keeps for itself, `type` in Rust, `await` in JavaScript. The plugin has the list
  (`completion.keywords`); a word that is one in some places only, Kotlin's `open`, is an ordinary name, and
  so is any for a member in JavaScript, TypeScript and PHP. Scala, Dart, Zig and the others whose plugin
  lists none are not asked;
- the constructor's, `constructor`, `__init__`, `initialize`;
- one that fewer see: in Go `open` where another package uses `Open`, in Dart `_open` where another file
  does, in Python `__open`, which is `_Till__open` outside of `Till`. Where the old name of Python was such
  a one, or a class that has one gets another name, the places that write `_Till__open` are listed: no
  rename writes those;
- one that the language or a library runs by itself, `__len__`, `init` of Go, `toString()` of Java: the file
  is read as it would be, and the plugin says so of the definition as it does of any other.

A word of the language, a constructor's name and one that a use of Go or Python no longer sees are final.
For the others `keep` says that it is meant, with the line of the definition, for somebody may want `label`
to be the `toString` of its type, or with the lines that are listed (`_Till__open`, and Dart's, whose `part`
sees it). A name may say two of these, `__len__` for a method that code calls `_Till__open`: each is told,
and kept, by itself. An editor has no `keep`, and refuses.

**The new name may be taken.** Then the answer lists what has it under `` `fetch` is something else there
too ``:

- **`and one of them hides the other`: `apply` is refused**, for a call would mean something else from then
  on, and no compiler has to say so. It is a parameter, a variable, a type parameter, a definition or an
  import in sight of a place where the new name is written, `fetch(fetch)`
  (`engine/src/index/taken_names.hpp`); a member that a type around that place has from what it is built on,
  `load()` in a `class Till : Base()` whose `Base` has a `fetch`, or that another place which opens the
  namespace has, and in Java and Kotlin what the file's own package has in any source root that it is compiled with
  (`engine/src/index/seen_packages.hpp`), which is nearer than an `import till.*`, all of it whether that file writes the name or not (`engine/src/index/far_names.hpp`); a second `export { fetch } from './b'`; a member of the
  same type, or of one that is proven to be above or below it, which would override or be overridden, a private
  one of C++ too where it is `virtual` or the lower of the two; what
  another file of the same package has in Go, Java, Kotlin, Scala and C#, in `src/test/java` for `src/main/java` too; and a member of the type that an
  extension of Kotlin or C# is written for, which always wins (`engine/src/index/taken_beside.hpp`). And
  the other way round what uses the name with nothing that declares it, `fetch("/till")` of the browser's
  own beside a `load` that becomes `fetch`: see below. Choose another name, or rename that one first.
  `allow_heuristic` is about guesses and does not pass it, nor does `keep` of a file or a directory. Its own
  line does, `keep: ["main.py:4"]`, as each line of these two lists does: it says that this is meant. A use
  of the symbol on that very line then stays as it is too, as everywhere with `keep`, and is listed. Of
  more than 60 uses in one place the answer says that there are more, and no `keep` passes those.
- **`and may stand beside it`: stops nothing.** An overload that takes something else, a variable of Kotlin
  of a type that nobody says (`load()` calls it if it holds a function), a type of the same whole name in
  another directory: a project has the examples and the tests of several programs, and most of these are no
  collision. Of more than 60 the answer says so, and that stops nothing either. Under the list stands which
  of them a call may run from then on: one that takes as many arguments, `fetch(String)` for the `load("a")` of
  a `load(Object)`. Read those. And which none does, for they take another number, or a text where this one takes a number. In Rust what the type has
  itself hides what a trait gives it, so that is in the list above.

A name that the language or a library gives, `len`, `puts`, `Integer`, `maxOf`, has no definition here: that
the code uses it is what tells of it, in all code that sees the renamed definition by its bare name. That is
its file, or the scope that has it; the types that are built on its own, where a bare name may be a member;
the other places that open its namespace; the files of its package in Go, Java, Kotlin, Scala and C#; every
file of Ruby for what stands at the top of one; who imports it by name; and who takes all that a file has,
`from till import *`, `import till.*`, `#include "till.h"`, `using Till;`. A use in a class with a base that
is not indexed, or in a block of Kotlin or Ruby, may be a member of that: it is one that `may stand beside
it`. A call that passes a number of arguments that the definition does not take goes on to what it meant,
and nothing is told of it: in Elixir and Erlang, where `length/1` and `length/2` are two functions, in
Kotlin, and in C++ at the top of a file.

A name of another kind is none of these where the language tells the two apart: a type and a function of
Rust, a field and a method of Java, `$fetch` and `fetch()` of PHP (`engine/src/index/side_by_side.hpp`). Of a
`struct Fetch(i32)` of Rust, whose name is a function's as well, nothing is told: the compiler does.
The search gets half of the time that the one for the uses leaves. A file that it did not read, or that took
too long, is named under ``not read for a `fetch` of its own``, and `apply` is refused: what is in there may
hide the symbol. The same call again has more time for it, for the search for the uses goes on where it
stopped; `keep` of the file says that somebody looked.

A place that is not written, not listed as a question and not proven to be another's is still
named, under `left as they are, for what the name is read of there is taken to be something else`:
the lines of each file, which stop nothing (`indexer::NameUses::presumed`). It is a member of a value
whose type is of this workspace, not related, and has no such member itself, nor a base from outside,
where so many types have an `open` that no edge guesses at it; or `api.open` for a function `open` whose
module another file hands on as a value (`{ ...till }`, `[till]`). Of 1,480 renames that could be applied
in five projects 8 leave such a line, and those that were read are another's, so they are told. It is a
question, as a guessed edge is, where the code around says more than the type does
(`engine/src/index/name_checked.hpp`): the function names the type that has the symbol, or one related to
it, `if (door is Till) door.open()` with a `door: Named`, or that very file hands the module on. A type
that says nothing of the value (`Any`, `object`, `dynamic`, `mixed`) asks too. A base by another name, `Base =
Till`, `typealias Base = Till`, `const Kind = mixin(Till)`, relates the two types
(`engine/src/index/base_names.hpp`): their methods of the name are listed.

The diffs have the room that this leaves in an answer (24,000 characters): whole ones first, then 30
files by name and number of edits, then a number. Of one longer than all of it the first lines are
shown. Of lists too long for one answer each keeps its number, and has fewer lines
(`engine/src/mcp/tools/bounded_lists.hpp`).

A rename in 500 files or more whose search took the time of the answer says how much it is before it makes
the edits: `partial`, `65743 edits in 4350 files to make`, and the same call as its `next:`, which makes them
and may take longer than a tool has. It is told once of a rename in a session. A preview that runs out of
time reads 100 of the files at least with the edits in them, and says how many it did not: the `apply` reads
each before it writes any.

With a candidate
reference, an unexplained use, another definition that may be the symbol's, another thing that has the
new name and hides it, files still pending, or a search the deadline cut, `apply` is `refused` and
nothing is written; a preview
shows the diff and the same list, each line as `- path:line  <its text>`. The caller reads
them and decides:

- `keep: ["app/a.py:3", "docs/"]` leaves those as they are: a `path:line`, or a file or a
  directory for every use in it, the proven ones too. Those say a name that nothing has then, so the
  answer lists them. A definition is no use: one that overrides the symbol is renamed with it wherever
  it stands, and the answer says so. An entry that names no place the answer speaks of (a wrong line,
  `a.py:3:7`, a slip in a path) is refused by name, for what it was to keep is about to be written.
- `allow_heuristic: true` renames every one that is not kept. A definition among them is renamed with
  what overrides it and with every use of it, which the answer lists apart.

A write asks more than an answer does. In Python `self.gate.shut()` of a Box that gives itself a
`Gate()` is certain, and `relations` lists it so, though another file has `box.gate = other` of a
`box` that nobody tells the class of ([analysis/README.md](../analysis/README.md), "What an object
is given"). A `rename` of any `shut` that is a method lists that use as a question, and so does an
`edit_symbol` that takes one away (`engine/src/index/trusted_sites.hpp`). An editor's rename is
refused, of a parameter too that such a call names (`self.gate.shut(hard=1)`).

Neither passes what nobody looked at: with files still pending, or a search that did not get to its
end, `apply` stays refused, for a part of the uses written breaks the others. The answer says how
to go on: `settle`, or the same call, which goes on from there. A name with more than 5,000
unexplained uses is searched to the end once one of the two is given.

Nor does `allow_heuristic` pass a directory or a source file that cannot be read (its owner is
another user, say): what is in there may use the name, and no wait shows it. The answer names each
with the reason. Make it readable or `exclude` it, then `settle`; or list it in `keep`. A name that
its own file alone sees, a function in a function, asks for none of this.

`edit_symbol` refuses the same way when the edit takes the name away (a `delete`, or a body
that declares another) while uses of it are left: they would name nothing. `keep` lists
the ones that may, as for two functions that call only each other. The strings that spell it
(`getattr(lamp, "glow")`) it lists and lets be, as `rename` does. An editor's
`textDocument/rename` refuses too, from the same search over its open buffers, and has no
way to say `keep`: that is what the MCP tool is for.

**What no list of uses shows.** Some names are used where nobody writes them. A `rename`, an editor's
too, and an `edit_symbol` that takes the name away, a `delete` or a text that declares another, are refused
before anything is written, with the reason and its line, where one of these is seen
(`engine/src/index/mutation_safety.hpp`):

- a runtime calls it by its name: `_ready` of Godot, `init` and `handle_call` of a GenServer, a method
  of a Haskell `instance`, Swift's `description`, R's `print.till`, `build` of `build.zig`, Java's
  `readObject`. Or it would, by the new name;
- the name is made of parts: C's `RM_ ## x`, a member that a `#define` declares, `$isOpen` and
  `_isOpen` of a Swift property with a wrapper, the alias that an Elixir macro binds;
- something says it that is no code of the module: an entry point in `pyproject.toml`, a stub `.pyi`,
  `patch("app.load")`, `cast("Till", x)`, `TypeVar(bound="Till")`;
- another part of it is not joined with it: a `declare global` of TypeScript, a GDScript method that
  overrides it through `extends "res://base.gd"`, a `static` of a `.c` file that another one includes,
  C#'s `[Shop.Audit]` and `[Audit<int>]`.

Neither `keep` nor `allow_heuristic` passes these: edit such a one by hand, with what goes by its name.
A file is parsed for them only where its text has the shape. No macro is expanded and no framework's
code is run, so an answer without a refusal is no proof that there is none.

Rename checks the identifier and its role at the planned edit sites in TypeScript, Rust, Java
and C#. A contextual word can be legal at the declaration but not at a use. Rust raw identifiers
and C# verbatim identifiers are checked as written. An invalid site blocks the entire rename
before a diff or edit is returned. A Java public top-level type (class, interface, enum,
record or annotation interface)
rename that needs a different filename names the current and required paths; it never moves
the file. A qualified `edit_symbol` delete requires the full qualification: after deleting
`Till.open`, repeating the request will not select `Shop.Till.open`. Read lookups are unchanged.

**A use by another name.** Java reads Kotlin's `size` as `getSize()`, and Kotlin Java's `getName()`
as `name`: proven uses, and none of them spells the symbol. `references` lists them with the rest. A
`rename` does not write the accessor's new name: it refuses and lists each such place, an
overriding accessor too (`engine/index/accessor_uses`), until `keep` says that it is edited in the
same change; `allow_heuristic` does not pass them, for they are no guess. A name that an
annotation gives (Java's `UtilKt.other()` of `@JvmName("other") fun top()`) has no edge: such a
use is `unexplained`, "by its name in another language", and a rename leaves it as it is. `edit_symbol` lists them
as uses left behind, and `textDocument/rename` refuses.

An attribute of C# is written without the end of its name: `[Audit]` is an `AuditAttribute`. The plugin
says so (`extraction.attribute_suffix`), the use has an edge like any other, and a rename to
`TraceAttribute` writes `[Trace]`. Where nothing proves it, it is a question
(`engine/src/index/short_names.hpp`). Where one of the two is then called `Trace` and another
`TraceAttribute`, `[Trace]` is an error to the compiler: a rename that writes it, or leaves one that
stood there, is refused and lists the other, whose line in `keep` says that this is meant
(`new_name`, `engine/index/fixed_names.hpp`).

A framework has such names too: `belongs_to :customer` and `has_many :customers` are of the model
`Customer`. They stop a `rename` in the same way, `named there in another spelling`, until `keep` has
them. `class_name: "Customer"` spells the name and is written. `SyncJob.perform_later(1)` runs
`perform`, and `delegate :total, to: :cart` names a method of the order and the cart's by one word:
both stop a rename so too, for no edit of the word keeps what it does. Where Rails finds the class by its
file's name (`app/models/customer.rb`) the answer says that the file has to be renamed too.

#### An edit changes one definition

Before `edit_symbol` or `rename` writes a file, or shows its diff, the file is read as it is and as
it would be (`engine/edit/definition_guard.hpp`). Every definition the call is not about has to be
there still: by its name's place, its kind, what it is in, and the attributes, decorators and doc
before it. If one is not, the answer is `refused`, preview or not, and names it:

```text
other definitions it would change (1):
- function next_one (app/a.py:9)  would get `@cache`
```

What belongs to a definition is part of it (`analysis/extract/def_extents.hpp`): decorators,
attributes and annotations, `template <...>`, `export`, the declaration around a single name, the
doc comment, and what a plugin marks as `@doc.attribute` (Elixir's `@doc` and `@spec`). So:

- `delete` takes all of that. On a line it shares, only its own part goes, with one separator:
  `const a = 1, b = 2;` becomes `const b = 2;`, an enum loses one member. Where the rest would
  mean something else it is refused, with the cause and the others named: a name beside `...rest`
  in one pattern, an argument, a Go `const` the next one takes its value from, the only method of
  a Python class. A route goes with the call that names it. A constructor's parameter that is a
  field too (`class Line(val sku: String)`) goes, and the calls that pass it are not listed.
- `insert_before` stands above the attributes and the doc, `insert_after` below the whole
  statement. Between two statements or elements of one line they split it, never one statement.
- `replace_body` keeps what stands before the definition unless `text` brings the same: a text
  with a decorator replaces the decorators there, one with a doc comment the doc and all after it.
  An attribute that goes for that, and is not in `text`, is named under the diff.
- A `text` is written as it is given. Where that does not stand as the definition does, because
  indentation is the syntax and the text is written from the first column, its lines get the
  indentation of the place, and the answer says so (`engine/src/edit/reindent.hpp`). Where neither puts
  it there, for its lines are indented by two rules, it is refused: it would be part of the function
  above, or of the module. That holds for a statement that defines nothing too. The lines of a string of
  several lines are its value and stay. A Python `def`, `class` or `if` without a body, which the parser
  takes, counts as a parse error.

A file with CRLF line ends gets CRLF from every edit. The new file is on the disk before it takes
the old one's name (fsync, then the swap, then the directory): a machine that stops has one or the
other, never an empty one. On a disk that cannot swap two files in one step (NFS, sshfs, a drive of Windows
under WSL) the old one is taken out of its place first and the new one gets the name by a link, so that a save
made at that moment stays. For a moment there is no file of the name. A call that is killed then leaves it in
`.ulsp-tmp-w*` beside its place, and the next `rename` with `apply:true` puts it back before anything else and
is `refused`: settle, then make the same call. So does an `edit_symbol` whose symbol is not there, or that
takes a name away. Where a call in another container has the file, they write nothing till that is settled by
hand. No tool writes to a file on a disk that gives no second names
either (exFAT, some mounts). The answer is an error that says so, and the preview shows what to write by hand.
A file that a program has open for writing is not written either, where
the system tells it: on Linux and Windows, not on macOS, and not on every network disk. There what that
program writes after the edit is lost.

Not seen as a part of the function below it: a Haskell type signature and an Erlang `-spec`. They
stay after a `delete`, and neither parse check nor definition says so.

New parse errors are counted in the scripts and styles inside a Vue, Svelte or HTML file too.

`ulsp sg --rewrite` is not checked so: its pattern may well be meant to change many definitions. It writes by
the same steps, puts such a file back first too, says which (`put back: …`), and goes on with it.

**One symbol, several definitions.** No edge joins the parts of a C# partial class, a Ruby
class opened again, the blocks of a C++ namespace, or what TypeScript merges; a rename of one
alone would be half a rename (`engine/index/symbol_parts.hpp`):

- In one file they are proven, and renamed together, when one scope has both and a name of
  that scope means one thing: a getter and its setter, the overload signatures of a
  TypeScript function, a class under each branch of a condition. Overloads of a language that
  has them are different functions, and so are the classes of two callbacks.
- In Elixir a function is a name and how many arguments it takes: the clauses of `open/1` are one,
  with the head that gives its defaults, and `open/2` is another. What names it so goes along: a
  `@spec`, `defoverridable open: 1`, `@compile {:inline, open: 1}`, `import Till, only: [open: 1]`.
  A call that passes another number is another function's, in Erlang too, and nothing is asked of
  it. One that does not say how many (`apply(Till, :open, all)`, `{Till, :open, [1]}`) is asked
  about where the module has an `open` of another number.
  A `defdelegate open(n), to: Desk` is renamed with the `open/1` of `Desk`, which it calls by that
  name, or with the `open(n, m \\ 1)` that takes what it passes (`index/delegates.hpp`); where that module is not indexed the rename is refused. A `@callback`
  beside a function of its name is asked about.
- Another file proves nothing: two programs of one repository may each have a
  `module Shop`. Where the language lets files share the name (its plugin's
  `receivers.unseen_names` and `directory_package`), the definitions there and their uses are
  listed, and `keep` or `allow_heuristic` says which they are. A C# part has to say
  `partial`, a Kotlin function `expect` or `actual`, and of two C++ types one is only declared.
- `edit_symbol` names the definitions that stay when it takes one of them away. That stops
  nothing: the symbol is still there.

Not resolved as symbol parts: a TypeScript interface augmented from another module and the
halves of a C# partial method. The mutation check can flag a matching `declare global`
type or member declaration without creating a reference edge or guessing an edit.

**Session dedup** (Probe's idea): with `dedup: true`, `explore` and `symbol` name source
already sent in this session instead of resending it. Sent is what an answer held whole
when it went out: a body that a budget cut, or that `explore` showed the ends of, was not
(`tests/engine/mcp/mcp_dedup_test.cpp`). Off by default in both: one session
serves many prompts (dz) and subagents (Claude Code), and a context can be compacted, so a
reference to an answer the model never saw is a hole in its context.

#### Moving a file

`rename` with a path as its `handle` moves that file, or directory, to the path in `new_name`, and
writes every import that led to it so that it still does
([ADR 0036](../architecture/decisions/0036-a-move-is-a-rename-of-a-path.md)):

```text
rename {"handle":"src/till.ts","new_name":"src/desk/till.ts"}

rename from src/till.ts
rename to src/desk/till.ts
...
-import { open } from "@app/till";
+import { open } from "@app/desk/till";
```

- **Both are paths from the workspace's root**, or absolute in it. `src/desk/` with its slash is
  "into that directory". A bare `desk.ts` for a file in `src/` is asked about, for it may be meant
  beside it. One word (`inc`) is a directory or a file of the root, unless a symbol is called so too:
  then it is asked about, with the call for either (`./inc`, or the symbol's `#handle`). A file of that name
  that is not indexed is named too, and that `git mv` moves it: the symbol's is the one call then.
- **The style stays**: quotes, an extension or none, relative or an alias. Where no alias leads to the
  new place a path does. An import that still leads there (`./till` for `till.ts` that became
  `till/index.ts`) is left alone. One that says the new path already, and led nowhere, is listed.
  Where a bare name becomes a path, it has its ending if Node wants one there (`module` or
  `moduleResolution` is `node16` or later, an `.mjs`, a `.js` of a package with `"type": "module"`), or
  the file's other paths have theirs. A name of `exports` or `imports` has one if it had one before.
- **TypeScript and JavaScript**, with Vue, Svelte and Astro: `import`, `export from`, `import()`,
  `require`, with a comment before the path too (`import(/* webpackChunkName: "till" */ "./till")`), the
  `paths` and `baseUrl` of the tsconfig, `exports` and `imports` of a package. `./till/`, `.` and `..`
  are the directory, whatever file is beside it.
  **Python**: absolute and relative; `from app import till` where `till` is the file, in a statement of
  its own if others stay, in the order that they had (of `lamp, till, bell` that makes three: Python loads
  them in this order, and the last of two with one name has it); `import app.till` with each `app.till.`
  below it. **C and C++** includes, and the
  `__has_include` of a directive that asks for the same header, by its own quotes or brackets, **Ruby**
  `require` and `require_relative`, **PHP** `require` and `include` (up a directory it is
  `__DIR__ . "/../dep.php"`, for PHP looks for `../dep.php` where the program was started), **Lua**
  `require` wherever it stands and `pcall(require, "app.till")`, **Sass** (a module keeps the name that
  its URL gave it with `as`), **CSS** and **HTML**.
- **Python finds a module where it did**: `import config` of a `config.py` in the root is written as
  `import app.config as config` once that is in `app/`, beside the file that imports it too, for Python
  looks there only for a file that is run as a script. A package that goes with the directory it is
  found from (`backend/app` to `services/app`) keeps its own name. Out of `src/` a name stays, but not in a
  file that stands in `src/` itself: `python src/main.py` looks there alone. Into `src/` one stays where
  a setting of pyproject.toml, setup.cfg, setup.py, pytest.ini or tox.ini in the root says `src`
  (`where = ["src"]`, `{"": "src"}` of `package_dir`, Poetry's `from = "src"`, Hatch's `packages = ["src/app"]`,
  `pythonpath = src`; a comment or the word alone is none), and stops the move
  elsewhere, as one that two files answer to does (`util.py` and `u/util.py` for `import util` in `u/`).
  So does one that may be of a module which is not here: `import json` in `tools/run.py` is
  `tools/json.py` for `python tools/run.py`, and Python's own for `python -m tools.run`.
- **A Go file that gets another name in its package** has no import to change. Where its `init` changes
  places with that of another file the answer says so under `what changes with the new name`, for the go
  command takes the files by their names. Two that no build has together are not compared (`a_linux.go` and
  `b_windows.go`, but a build for Android has those of Linux). Not told: variables of two files whose values
  depend on that order.
- **`x.ts` that comes beside an `x.mts` or `x.cts`** is imported as `./x`, which it is to TypeScript. Bun, and
  Vite by its order of endings, take the `x.mts`: nothing here says so.
- **What the moved file imports** is written from its new place, a file that is not indexed too
  (`./logo.svg`, `__DIR__ . "/../vendor/autoload.php"`).
- **What names the path and is no import** is listed and not changed: `jest.mock("./till")`,
  `#if __has_include("till.h")` in a file that does not include it,
  `patch("app.till.open")`, `import_module(".till", __package__)` or with `"app"`, Lua's
  `package.loaded["app.till"]`, `File.expand_path("../src/till", __FILE__)`, a list in `CMakeLists.txt`, a
  page, a symbolic link to it (`- pkg/till.ts  a symbolic link to ../src/till.ts`; an answer says if not
  every directory could be searched for those). `./index.ts` is looked for below its own directory. In Python code also
  `app.till.open()` below an `import app` or `from app import core as c` with `c.till`. The first 20 have
  their line, the others are named by path and line; where there are too many for that, the last are a
  number, and the word that a text search finds them by.
- **A path that is made when it runs** is listed where a string says the directory of what moves up to its
  last `/` and goes on with something put in: `${x}` in a script, `#{x}` or `%s` in Ruby, `{x}` or `%s` in
  Python, `$x` or `{$x}` in PHP, the `*` of a pattern (``import(`./locales/${l}.js`)``, `"src/*.rb"`), or is
  joined to the next by `+` (`..` in Lua, `.` in PHP, `%` in Python too): `"./src/" + name`,
  `__dirname + "/src/" + name`. In Python and Lua so is a module's name up to its last `.`
  (`f"app.{name}"`, `"app." .. name`). What stands behind has to fit, as `.js` does. Not read: a path that is
  given in parts (`path.join(dir, "src", name)`, `os.path.join("app", "till.py")`), one whose directory is a
  variable's, `**`, `getattr(app, "till")`, `__import__("app").till`, `pkgutil`, and the name of a module in
  the root (`"till.open"` for `till.py`) but where `import_module`, `__import__`, `run_module` or `patch`
  takes it: one word is any word elsewhere.
- **An import that goes through a symbolic link** to a directory (`./shared/till`, where `shared` leads to
  `common`) stops the move of `common/till.ts`: no index follows a link, so nothing could check a new text.
  Not seen: a link in `node_modules`, and one that an alias leads through.
- **What the moved file names by its old place** and is no import is listed too, and not changed:
  `vi.mock("./dep")`, `new URL("./dep.ts", import.meta.url)`, `require.resolve`, a page's `src` and
  `href`, and what is put behind its directory (`__dirname + "/data.txt"`, `dirname(__DIR__) . "/a.php"`).
  Only what is there from the old place, and is not from the new one.
- **An import that nothing here can place** may be of what moves: an alias of a bundler, `paths` of a
  tsconfig by another name, Python below a source root. When all of its path but the alias is the
  end of the moved file's (`@/till` for `src/till.ts`), it stops the move, as an import that no
  spelling keeps does, and `keep` gets past it. One word (`import debug from "debug"` beside a
  `debug.js`) is listed only. A package that the package.json of the importing file's directory, or of one
  above it, asks for is neither, nor one that is in a `node_modules` there.
- **`till.d.ts` beside `till.js` goes along**, as `.d.mts` and `.d.cts` do and `till.pyi` beside `till.py`:
  a type checker reads the declarations for the file. Alone they are refused. Beside a `till.ts` they
  stay: TypeScript reads the source first.
- **A file that the index left out for a long line** (an icon, a bundle) is read for the move where it
  has the name of what moves in it, or an import that leads there by another (an alias, a package's
  name), and its imports follow. One that is in the index and that nobody can read (a zero byte behind its first 8,000, its extraction failed) and that has the name in it
  is listed under `not read, and may import it`.
- **A directory** goes with all that is in it, up to 5,000 files and 64 MiB, empty directories too, each
  with its mode. With a symbolic link or a repository in it, it is refused. The answer names the
  directory and how many files are in it, not each. Into a directory that is there, it goes beside what
  is in it, and the answer says that it was there.
- **An answer has an end** (24,000 characters): of many files the first are shown with their diffs, 30
  more by name and number of edits, and the rest as a number. The summary counts them all, and what is
  left to decide always has its room.

Refused, with the reason and nothing written:

- an import that no spelling keeps for certain (`keep` says that you edit it yourself; `allow_heuristic`
  says nothing here), files that are not indexed yet, and one that changed since it was; a directory
  or a file that cannot be read and may import it, until `keep` has it;
- a file at the new path, also one with the same text: all that are in the way are listed. Another name of
  the same file, or the new file that a call which was stopped had put there, counts as done, and the
  answer says `there before`. A path outside the workspace, a directory on the way that is a link, and
  two names of one file whose text has to change;
- what version control keeps, from there or to there: `.git` (a directory, or the file of a worktree) in
  any case, `.hg`, `.svn`, `.jj`, and a bare repository by any name, the workspace itself too, but not a
  worktree that has its place in one. A hook that is put there is run by the
  next commit. So is a directory that has one in it. No other tool writes there either, `edit_symbol`,
  `rename` of a symbol and `ulsp sg --rewrite`, also where an `ulsp.toml` has it indexed. And a place that
  no index ever sees: `.ulsp-tmp-*`, `.ulsp`, `src~`;
- a path with a control character in it, of any tool: the disk reads a name to its zero byte, so the file
  would be elsewhere than the answer says. On Windows also a name that is another one there (`a.ts:b`,
  `a.ts.`);
- a directory whose owner, group or access list this account cannot give to the new one: others would get
  into it, or its owner would not. One that you make yourself first is used as it is;
- a file whose directory this account may take nothing out of, read-only or like `/tmp`: the new one would
  come, and the old one stay. Windows says that only when it is tried, and there it is under `still there`;
- a disk that can neither rename a file without replacing another nor give it a second name (exFAT on
  macOS, some mounts): what is saved there meanwhile would be lost;
- an import whose new path has a sign that means something else there: `#`, `%`, `?` in a script, a style
  or a page, whose paths are URLs, `\` and the quote around it anywhere, and what a string would run
  (`${x}`). And one that names the moved file so already (`./a%20b.js`, `./till.js#top`, `./t\u0069ll`);
- an import of Python whose module would have no name that can be written (`my-till.py`, `class.py`), one
  with a letter that Python reads as another (NFKC: the sign of the kelvin is a `K`), or that would find
  another by it: a package `desk/` before `desk.py`, a `core.py` before all that is in
  a `core/` without an `__init__.py`, and for `from app import desk` a `desk` that `app/__init__.py` binds;
- `import app.till` that leaves `app`, in a file or a function that says more of `app` and has no other
  import of it, or whose new name (`desk` of `desk.till`) is a parameter or a variable where it is used;
- a Sass module of which a file and a partial are there (`colors.scss`, `_colors.scss`): Sass takes neither;
- `import app.till` whose uses have a comment in the name (`app  # ours`, and `.till` a line below): blanks
  and line breaks there are written over, a comment is somebody's;
- an import whose file, read again with its new text, would not parse or would lead elsewhere: with it
  each other that was to change in that file, for they are written together;
- a name of a package that its `exports` or `imports` close with `null`, a top-level module called like
  one of Python's own library (`time.py`);
- an include that is found through an include directory which moves itself (`-Isrc/inc`): once the build
  says the new one it is right as it is. Where a compile command names the directories, a header in
  `include/` is found there only if that is one of them. And one that a compiler finds before, in a directory
  outside of the workspace (`-I/opt/sdk/include -Iinc`, and a header of that name is in both), now or by the
  new name. Only a directory that begins with `/` is looked into, so none on Windows;
- a file whose place says what it declares: Java, Kotlin, Scala, a Go file that leaves its package or
  its builds, Rust, C#, Swift, Elixir, Erlang, Haskell, Elm, Clojure, OCaml, and a class that
  composer.json's PSR-4 rules or Zeitwerk load by its path. The answer says what else has to change.

Every edited text is read again as the index will read it, and has to lead to the moved file, before
anything is written. On the disk the new name comes first, then who imports it, and the old one goes
last. When a file cannot be written, those before it go back and the new names go. A call that is killed
half way, or one of whose files cannot go back, leaves both, every import finds one of them, and the
same call goes on from there.

- **A file whose text stays is the same file under its new name** (a hard link, then the old name goes):
  a process that has it open, a database or a log, goes on writing to it, and its other names, times,
  owner and attributes stay. On another file system it is a copy, and so it is where the file system has no
  links, or refuses this one. The answer says so. On Linux and Windows an old file that a process has open for
  writing stays then, and is told; elsewhere what that process writes from then on is in neither. Without links a file that is not indexed is renamed instead, never onto one that
  is there. If a file that moves or is written has its name in it, the move is refused, and says to move
  that one by hand first.
- **On Windows a file that somebody has open may keep both names.** A program that does not share the
  removal of its file (SQLite, Python, Go, a stream of C++; Node and Rust do share it) lets nobody take a
  name away. The move is made all the same, status `applied`, and the summary says `1 path could not
  go`: the old name is under `still there` with the reason. The two are one file, so what is written
  goes into both. The same call takes the old name away once the program is done. Where the disk gives
  no second name (FAT, a directory of OneDrive) such a file that is not indexed stops the move before
  anything is written.
- **A move that was stopped** names under `still there` what of the new files it could not remove, or did
  not, for somebody had written to it or put another file there, also one with the same text. The summary says `not made, and not all of it is undone` then, and
  `nothing was written` only where that is so. The same call goes on from such a file.
- **Somebody else moves or removes the old file while the call is at work**, another server or `git mv`: the
  summary says so, and the body names each under `moved or removed by somebody else meanwhile`. Where the
  file is found at another place too, or the new one is gone as well, the status is `error`: which place is
  wanted, only the two who asked know.
- **A file whose text changes** is written anew, as by every edit: its other hard links keep the old text. Where
  a program has the old one open for writing, that stays beside the new one, and is told.
- **An old name goes by way of a `.ulsp-tmp-o*` directory** beside it. While it is there the new one is
  read once more, and has to be that same file, or the one that this move made, with the planned text and the
  access rules of the old one;
  else the old one goes back, and the answer lists it under `still there` with the reason, status
  `error`: there are two files then, and somebody has to take over what the old one has. Where somebody removed
  the new one meanwhile, the answer says to keep the old one, and to make the same call again. An empty
  `.ulsp-tmp-n*` directory beside the new one is then kept as the record of it, for the same call: that,
  or the next move of the file, removes it. It is of that old file alone: another one with the same text
  finds the new one in its way. Who deletes the old file by hand removes it too. Of a process
  killed at that moment the same call finishes the file or puts it back, and one to another place puts it
  back: a file with the same text there is not its new one. A script whose declarations
  could not follow it is an error that names them, not `applied`.
- **What a killed call had staged** is removed by the record in the name of its directory
  ([ADR 0036](../architecture/decisions/0036-a-move-is-a-rename-of-a-path.md#what-is-on-the-disk-when-a-call-is-killed)),
  where the file that it is of is there with one of its two texts and the same access rules, and where a text was not written to its end. Every other `.ulsp-tmp-*` stays, for what is in it may
  be the one copy of a save, and each answer names it, a preview and a refusal too, under `left by a call
  that was stopped`. No index sees such a directory. Where the new file of such a call is in the way, for
  the old one was edited since, the refusal says that it is that, and whether somebody has written to it.
  The name of such a directory ends with the number and the start of the process that made it. While that
  one runs, nobody else touches it. Whether a process in another container runs is not seen from here, nor of one
  in this container before it was started again: what such a one has staged stays, and the answer says where it was
  made. If no call is at work there, look what is in it, move a file that is out of its place back by hand, and
  remove the directory. A process on another machine is not told from one that is gone: let one at a
  time write to a workspace that two of them share. Without a `/proc` to read (some sandboxes) the number alone counts: if it
  is that of another program by now, look what is in the directory and remove it, then make the same call.
- **An apply after a preview is of the same files.** One that came into a directory since, or went from it,
  makes the answer a preview again. So does a directory, an empty one too, and one that is at the new path by
  then.
- `git` sees the rename by the content, and nothing is added to its index.

A name that differs in its case alone, or in what the disk takes for the same (`É` and `é`), is renamed
where it is. Where the disk keeps the old spelling, the answer says so.

Not seen, and so to be looked at:

- what imports or names the path in a file that the index leaves out: ignored, binary to git (UTF-16 is), over 4 MiB, a kind that no
  plugin reads (`.txt`, `.ini`, a `justfile`). Every answer says so in one line. In such a file that goes
  with its directory, paths to what stays are not listed either;
- a path with an escape of the language in it in a style, PHP, Ruby or Lua (`"./t\x69ll.rb"`): nothing
  says what it names;
- that a new ending is of another language, or of another kind of module: `till.ts` with types in it is no
  `till.js`, and `till.mjs` with an `export` in it no `till.cjs`. The ending is asked for by who calls, who
  changes the text first;
- a file of Python with a letter in its name that Python writes another way (NFKC): `import ﬁ`, with the one
  sign for `fi`, looks for `fi.py`;
- that a `core.py` which comes beside a `core/` without an `__init__.py` hides what is in that from Python;
- that git ignores the new place, where the index does not look, and that a script finds a module only
  because both stand in the workspace's root;
- another process that moves the same files at that moment. Neither takes a file from the other: one of
  them finds its target taken, or its new file gone, puts it back, and says what is left. They do not wait
  for each other, so the imports may be of the one and the file of the other: ask again.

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

### What is known of the tests

"0 tests" was printed for a method that three lines of a test file call, for no edge led there, and
was read as a fact. So `impact` and `explore` never print that number. The words after `tests` are
one of these, in the headline, in the risk and over the list
(`engine/include/engine/index/test_evidence.hpp`):

| Words                              | What it means                                                                  |
| ---------------------------------- | ------------------------------------------------------------------------------ |
| `2 proven`                         | proven edges reach these two test files, and no other was found that may       |
| `2 proven, 1 possible`             | and one more that only may run the change                                      |
| `none proven, 3 possible`          | run these: nothing better is known                                             |
| `none proven, at least 3 possible` | the same, and not every place was looked at; the last line says why            |
| `2 proven, maybe more`             | none that may was found, and not every place was looked at                     |
| `unknown`                          | none was found. A test may still run the change: this is no "nothing tests it" |
| `none in the index`                | no file the index has is a test                                                |

Proven edges are followed to the end, whatever `depth` says: it bounds the dependents that are
listed, and a test six calls away breaks as one beside the change does. A class that has a changed
model by an association (Rails' `has_many :lines`) is listed, and followed to what calls `lines` in
it; what only names that class is counted among the uncertain dependents.

A test is **possible** when a guessed edge leads there within the depth (three hops in `explore`),
when it writes the name of a changed symbol where no edge says what that means, or when it makes an
instance of a class one of whose methods leads to the change. Its places are listed with it:

```text
tests (none proven, 4 possible):
- possible: test/line_test.rb:22, 58, 96
- possible: test/desk_test.rb:14 (a guessed edge)
- possible: test/till_test.rb (makes an instance of a class that leads there)
- possible: test/drawer_test.rb (as above)
```

The last kind is for calls no edge can record. A server calls `app.call(env)`; that `app` is a
`Logger`, whose `call` makes the `Cover` whose `close` changed, only the test that makes the
`Logger` says. It is followed from a method whose name another definition has too, or that overrides
one: who calls any other the edges say. And twice, no more: over a third the walk finds nothing
new in rack and most of the program in django (`engine/src/index/far_tests.hpp`).

Both ways together look at 200,000 edges for an answer, the proven ones first. Where that is not
enough, or the deadline comes first, the answer says so in the counts (`at least 40 possible`,
`maybe more`) and in a line: ``more depends on this than the walk to its tests looks at: `ulsp
affected` does``. `--json` has it as `test_walk_cut`, `ulsp/impact` as `testWalkCut`.

`(a string)` is a string that spells the name, told where nothing better was found. A possible test
is never counted as proven, `allow_heuristic` or not, and the risk stays that of a change without a
test until one is proven.

A test file above the 4 MiB index limit is searched as text, to its end and up to 64 MiB: a name that it
writes is possible evidence only. The answer names one that is larger, or that could not be read, as
incomplete coverage, including in `list: "tests"` and when no tests are indexed. A size exclusion
does not require a retry. The `list: tests` cursor continues through selected paths first,
then through the named coverage gaps; each counts toward `limit`.

The proven ones are listed the nearest first, as many as have room beside the dependents, and the
answer says how many more there are. `list: "tests"` has them all, a page at a time: the list
`ulsp affected` prints ([cli.md](cli.md#test-selection-in-ci)), those that proven edges tie to the
change first, and why, where it is every test file. The answer names that call each time, for of the
tests that run a function proven edges lead to under half ([evals.md](evals.md)). A deadline that
passes makes it every test file too, with `status: partial` and no cursor: the next answer has
another list, so the `next:` is the same call from its start. The dependents have no cursor either
where the deadline cut the walk to them, or with `allow_heuristic` the search for what the diff takes
away. Source over the size limit is in no index: where it may be one more test, or lead to one, the
list is `partial` too and names it, without a `retry_after`. So it is while a path cannot be read, for a
test in there is not listed.

The search reads test files alone, for the names of the first 50 changed symbols, until the
deadline. It parses 256 KiB of them, or 64 KiB where a test is proven; what it left is said:
`not read: 12 test files that may write the name`. It does not look for the names of what depends on
the change: `ulsp affected` does, and prints a list that is safe to run.

A test file is one that the plugin of its language calls so by its path (`x_test.rb`), or one with a
test in it that is reached: Rust's `mod tests` counts. A helper in `test/` is none.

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
- `More` (path/y.ext:LINE) — 1 caller in `pathA`; unexplained: <the uses no edge explains>; tests: `pathT`  #handle
- `Other` (path/x.ext:LINE) — 0 callers proven, unexplained: <what a zero says>; tests: none proven, 1 possible: `pathU:3, 9`  #handle

**Uses of `Name`** (N; M in tests)

- path/caller.ext:LINE in `caller`: `<the site's line>`
- tests: path/x_test.ext:14,15,31,40
- that is all N; unexplained: <the uses no edge explains>

2 other definitions of `Name`, whose uses are not above: path/z.ext:LINE, path/w.ext:LINE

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

Callers exclude test files: those are the `tests:` segment, behind the `;`. A symbol only
tests call reads `0 callers proven outside tests, unexplained: …`. A type has its references beside
its callers, who make one: `1 caller in `pathA`, 2 references in `pathB``, and `0 references proven`
where it has neither. What the deadline cuts
makes the answer `partial` and is named where it is missing: in the tests segment
([what it says](#what-is-known-of-the-tests)), and after `unexplained:` at the end of the uses. It
never costs the source, nor a use that an edge proves: each search for more (who depends on these,
what else writes their names) may take half of the time that is left when it begins, so the next one
has its turn, and the files to show are read before the first. `impact` and `symbol` share their
time the same way. The summary's `source for 5` counts the symbols of which the answer has at least
the first line; the others are under `Not shown above`.

A use marked `(uncertain)` has an edge that is a guess. One marked `(unchecked)` stands in a
function with a proven use of the symbol, is not proven itself, and is in a file past the 1 MiB:
nothing speaks against it, and `explore` did not look. The heading counts both.

A container that several files open (a C# partial class, a Ruby class) is one symbol in both
sections, at the place that was ranked first, and used wherever any of its places is.

**Uses of** is one section per symbol, never per name: two methods `drain` are two, and
two symbols of one qualified name have their file beside them. A use by the name an import gives
(`from till import open_till as unlock`, then `unlock()`) is one of them. Every use is listed. Those
outside tests have their line of code while that is at most 5,000 characters, about what the text
search it saves would print, and has room in the budget; more are one line for each file, as test
files always are: `- lib/a.rb:3,17,40`. A whole list without code says more than a cut one with it. A hub's list ends after 40 files, and after 40 lines of one. The last
line says whether that is all, for an agent that reads "+8 more" searches the text for all of them
again:

```text
- that is all 20; unexplained: none found in the indexed files
- that is all 6 known; unexplained: 2 uses of the name: lib/b.rb:7, lib/c.rb:12
- 1204 of 3310 listed: `relations` with direction references has the rest; unexplained: ...
```

A use the resolver only guessed says how much of a guess it is: `(uncertain, 1 of 3 fits)`, or
`(uncertain, the only fit)` where no type proves the one definition it can mean. Where three in four of
a symbol's guesses say the same, and there are four or more, the heading says it for them, `(301; 300
uncertain, most 1 of 7 fits)`, or `each` where all do, and a line says only what differs. A guess that may mean several of the
symbols asked about is listed under the first of them. The others say how many there are and under which name, from three on:

```text
- 13 of the uncertain uses of `Registration::clear_readiness`: each may mean this one too
```

They are in the number of the heading, and a list that is not whole is not referred to. Where the
budget cuts the one that is, the section that names it ends in `cut to the budget` as well.

What the line of one symbol says after `unexplained:` or `tests:` the next one does not say again:
`unexplained: as above`, `tests: as above`, `tests unknown: as above` mean the last line above that
says anything there. A deadline cuts the search for them all at one place, and namesakes have the same
tests. The blast radius and the uses each begin anew, so what is `above` is never cut to the budget.

`Till#open`, `Till::open`, `Till.open` and `Till open` all mean the `open` of `Till`. What else is
called `open` is one line after the uses: how many, and where the first three are. A bare `open`
means each of them, and the best three are answered for.

`src/till.py:open_till` is the one in that file; when it has none, the file is shown and the
summary counts the name among those not found.

**A file that the query names is read for the rest of it** (`engine/src/index/file_answers.hpp`), its
code, its strings and its comments: `hierarchy.cpp incomingCalls` leads with the function there that
registers `"callHierarchy/incomingCalls"`, though no definition is called so. The up to three
definitions that write the most of what is asked come first, a name as typed counting for two words of
the question and what is on one line together counting twice. No word of the question that is a name
elsewhere comes before them. The summary says where such a name stands: `no symbol is called
"incomingCalls" (written at src/lsp/hierarchy.cpp:356)`. More than eight files are read for a name that
no symbol has, or for a question where none of them defines a symbol, and for nothing else, and
two names that the file defines need no reading of it. Of several files 2 MiB are read, and none that
changed since it was indexed: the others are named (`text not searched: app/log.py`), for what is asked
may stand there. A path with a space or a bracket in it is one in quotes (`"app/my tools.py"`), or as the whole query.
A path alone is answered by what is in the file,
not by the namespace around it; a file that defines nothing (`export * from './a'`) by its first 60
lines, those around what else is asked and where it writes the names that were asked for, and one that
was not read by why. `Not shown:` has the lines behind those. What it defines is not told of one that
changed since it was indexed.

Names typed are answered in this order, in `search`, `explore` and the LSP's `workspace/symbol`:
the name as spelled (`let`), the same but for case and marks (`Let`, `let!`), what starts with it
(`letterify`), what has it from one of its words on (`NOTE_LETTERS`), what has it anywhere
(`delete`), and last what has its letters, or a typo of it. How much a definition is used, what kind
it is, whether it is a test's and whether its owner ranks it lower
([`index.rank_lower`](config.md#ranked-lower)) order those that match alike. Given a holder or a
file too (`Cart#total`, `cart.rb:total`), what is elsewhere counts two steps less. Headings and
config keys come after all code that matches by a word of its name or better.

`explore` shows the source in the order of its list: a file stands where its best match does, however
many weak ones another has, and the sum of the matches decides only between files whose best is
alike. Where one name is all that is asked, its definitions come in `search`'s order; beside other
names, the one nearest to those comes first. Of `lib/till.py open`, or `lib/ open`, only the `open`
in that file or directory is meant, when it has one. A name written as code (`watch.max_wait`,
`open_till`) comes before a plain word beside it (`below`), a config key too when it is written whole.

A route is found by its path, with its method or without: `POST /api/queues/mail/pause` is the route
`POST /api/queues/:name/pause`. A value fits a parameter of any spelling (`:name`, `{name}`,
`<name>`), and a prefix that only one of the two has (where the server is mounted) is no difference.
A file of that very path comes first.

Of a name or path nothing here is called (`ULSP_MAX_THREADS`, `textDocument/hover`), the words are
asked for as a question's are: the definition whose comment speaks of it leads. The summary names it, and
the name here that it is a slip or two away from: `no exact match for "Till.opne" (nearest: Till.open)`.
Asked for alone, it is answered for that one, which the answer opens with: `no symbol is called
"Till.opne", this is about Till.open`. Not while files are still to be read, for one may have the very name.

A query is a bag of names or a **question**: from three plain words on, more than one word and a
`?`, and two
lower-case words that are not each a type's or a function's name here (`certificate
pinning`; two the code uses neither of are names spelled wrong). A name in it means the symbol; a plain word of a question does not (`letters` is
what it is about, not the YAML key of that name), nor does `Node`, which may be a product, nor
a name spelled otherwise than the definition (`PayBridge`, of `paybridge`): those are among the
things asked for, and what answers most of the question comes first. `openPool`, `open_pool` and
`Pool.open` are code and mean the symbol. Words that spell a name when joined are
that name: `session manager` leads with `SessionManager`, `session_manager` or
`sessionManager`; in a longer question such a type or function is among the first. A
question that names no symbol is answered by the
definitions that cover the most of it: its words against a definition's name, what holds
it, its doc comment and its path, in any inflection (`dropped` / `drop_stale`, `letters` /
`LetterTable`). What these say adds up, and a doc comment with several of the words in it
counts nearly as a name: its first sentence finds its definition. A word counts by how few
definitions have it and how few comments say it (`up` is in few names, but people write it
all the time). A field, and a function of one line, come after what does the work. Of a
topic of two words, `search` lists what has one of them in its name, or both in what holds
it and its comment; a file's path alone is no match unless nothing else is. `function` after `which` or
`what` is what is looked for, not a word to find, and `too`, `many` or `all` count little. The
words of a list (`Node, Deno or Bun`) are examples of one thing and count as one word together.
Tests, vendored and generated code, the keys of data files, the classes of a style sheet and
what a document holds, its headings and its examples, rank below code unless the question names
them or their file. When code matches too, by
name or by its doc comment, no heading or config key is among the best of the answer, and
code has the first files and the first of the source budget (`authentication`: the
classes, then the heading).

When no word of the query is known here, nor close to a name of six letters or more, the
answer is `not_found` with the nearest names, never a page of guesses. Of a question some words
of which are known, the summary names the others: `no name, path or doc comment here has "flurb"`. The
code itself is not searched for them, but in the files that the query names.

Two shapes. **Focused** — a query term names a symbol exactly, or the query is a question
(its best answers, up to 5): these symbols'
uses (each site's line, as grep shows it) and callees replace the neighbours'
bodies, and only the named symbols' source is shown (at most 3 per name; a body over
60 lines shows its first 40 and its last, split by a gap, or, where the query's other words stand
further down, its first 12, up to three such lines with six around each, and its last); walked
neighbours get a quarter of the source budget, and only for a question or when some term named
nothing. Under `Not shown above` a query of names has what is left of them and of the files shown, and
`next: explore` asks for the former alone. The source
asked for is the last thing a budget cuts: it has half of it if it needs that, best match first,
and the best one is shown up to where the budget ends. Of the uses
what fits is listed, those of the best match first; a list that is cut ends in a line that says so
(``- cut to the budget: `relations` with direction references has all 20``), and symbols whose
uses have no room at all are named. A blast radius that is cut ends in `- +3 more`, and a first line longer
than its share gives up its last parts, the tests before who uses the symbol: ``cut to the budget: `impact`
has the rest``. **Otherwise** a
`**Relationships**` section (`**calls:**` / `- A → B`, resolved edges only — candidate
edges are guesses) and source chosen by score per character. Namespaces and modules
span whole files: their source is never shown, the ranking walk does not spread
through them, and one that several files open answers no question where anything else does.

Of two files called the same that define nearly the same, in the answer to a question the
better one is shown and the other named in a line (`scheduler/multi_thread_alt/queue.rs
defines nearly the same as scheduler/multi_thread/queue.rs`). A symbol asked for by name is
shown wherever it is.

### `path`

Under each symbol of a route is the line where it uses the next one: the call to read, and to change.
Under the last is its definition, and so it is where no name in the code says the use, a route's
handler or an override.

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
     14	    kp_short()
 → function kp_short (pkg/kpaths.py:5) #…  [calls]
     6	    return kp_target()
 → function kp_target (pkg/kpaths.py:1) #…  [calls]
     1	def kp_target():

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

When the shortest route is longer than `max_hops` allows, `next:` has the call with as many hops as
it takes; past 12, the most there are, the call for the first 12, to the symbol there.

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

### `structural_search` patterns

A pattern is one statement, expression, definition or class member. It is read as each in turn, so
`foo($$$)` finds calls in C, C++, Java, C# and PHP too, where a call alone is no statement; PHP
needs no `<?php`. A pattern that is none of them is an error, and so is one with a metavariable
inside of a token, which nothing could match: never an answer of 0 matches.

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
`partial`. So it is where a file of the language could not be read, now or when it was to be indexed,
or grew over the size limit: `not searched (1):` names it. A directory that cannot be read is counted
in the `index:` line, as in every answer. The answer repeats the rules under the query (`rules:
inside `…`; not has `…``); a rule that does not parse is `isError` naming the rule.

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

Adding or removing a source declaration's export marker is a signature change even if its
declaration text otherwise stays the same. After reopening a checkpoint, use an epoch from the
newly opened host: the checkpoint is a baseline, not a saved log of prior MCP epochs.

A definition cut from one file or scope and pasted into another unchanged is one
line, at its new place, with the new key's handle:

```text
moved  function carried (pkg/old_home.py:5 → pkg/new_home.py:4) #…
```

The pairing is an equal `body_xxh3` — the hash of the whole definition's text, with the
decorators and attributes that stand before it (`@cache`, `#[inline]`) — between one removed and one added definition of the same kind. A definition moved
within its file keeps its key and is no change. One that gets a decorator, or loses it, is a `body`
change; a comment before it is none.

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

`ulsp explore`, `map`, `sg`, `trace` and `changes` print the same text through the same
answer functions (`engine/include/engine/mcp/code_tools.hpp`). `search`, `symbol`,
`relations`, `impact` and `path` answer the same questions in a layout of their own: for a
script the contract is their `--json` ([cli-json.md](cli-json.md)). `ulsp sg`'s `--inside`,
`--has`, `--not-inside` and `--not-has` are `structural_search`'s `rules` (`ulsp sg --rules
<file>` is the lint rule file, a different thing). `ulsp help` names the tool each command
answers for.

## Performance

`engine_mcp_bench <root> [samples]` (an optimised build with tests, after
`ulsp init <root>`) times the tool handlers end to end: argument parsing, query,
rendering, budget. Targets: `relations` / `impact` at depth 5 p99 ≤ 50 ms,
`explore` p99 ≤ 300 ms.

It asks about 200 symbols that something calls (`samples`), and `relations` and `impact` about five
times as many: the first by the hash of their key, so that an index with more symbols asks about
nearly the same ones. By row, 916 more symbols on django moved a hub into the 200 and the p99 of
`impact` from 0.6 to 2.3 ms, while the same calls had become faster. Each line ends with the slowest
call, which says whose change it is.

`engine_mcp_replay <root> <calls> <answers> [passes]` (same build) puts the calls of a file to the
tools, one a line, and writes down what each answers and what it took. Two builds over one index: `diff`
of their answers is what a change did to them, and under callgrind, whose counts no load moves, what it
saved. `bench/replay_calls.ts <checkout> <endings>` makes such a file, for a project in Go, Java, Kotlin,
Python, Rust, Swift or TypeScript.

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
`ToolRegistry::add` rejects a bad name, a duplicate, arguments that contradict themselves
(a default out of range), or `_meta` that is not a JSON object, at startup. The tool set is
fixed for the server's life. `bin/dev golden contract` records the new tool; a changed name,
default or limit it refuses. A test caps what `tools/list` costs a session (`Contract.WhatTheModelReadsOfTheToolListStaysSmall`). A new tool name needs an amendment to ADR 0012. Descriptions state
facts, never orders (pinned by
`EngineMcpConformance.DescriptionsAndInstructionsStateFactsNotOrders`).
