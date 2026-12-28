# 0012 — The agent surface: fourteen MCP tools, and `explore` text kept compatible with codegraph

**Status:** Accepted, amended 2026-12-08 (two tools, one `map` mode — below)
**Date:** 2026-12-07

## Context

- The production consumer (dz) calls only `codegraph_explore {query}` and parses the
  returned **text** with two regexes (`developerz.ai
  packages/review/src/related-context.ts:373-460`, `packages/agent/src/repo-qa.ts:54`).
- Agent-UX evidence ([research](../../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)):
  few task-named tools; verbatim line-numbered source so no follow-up Read; flat
  ~3–6k-token answers with paging; text with `path:line` over JSON. Adding tools
  does not change agent behaviour; improving the one they call does. codegraph
  removed `context` and `trace` because agents misused or ignored them.
- codegraph returns success-shaped text when the index is missing; dz cannot tell
  "no results" from "no index" (dz contract #3).
- MCP tool names, parameters and the `explore` layout are a public contract: agent
  prompts, dz code and user configs pin them.

## Decision

Server name `ulsp`. Tool set (parameters and return shapes:
[slice 13](../../plans/2026/12/07/101-finish-engine-replace-codegraph/13-mcp-server.md)):

| Tool                | Kind  | Purpose                                                                                           |
| ------------------- | ----- | ------------------------------------------------------------------------------------------------- |
| `explore`           | read  | Primary. Query → blast radius, relationships, ranked source grouped by file                       |
| `search`            | read  | Ranked symbol search                                                                              |
| `symbol`            | read  | One symbol (or file outline) with one-hop callee signatures                                       |
| `relations`         | read  | callers / callees / implementations / overrides / tests / imports / importers                     |
| `impact`            | read  | Handles, diff, ranges or git range → transitive dependents, tests, risk                           |
| `path`              | read  | Path(s) between two symbols, source line per hop                                                  |
| `map`               | read  | repo_map (personalised PageRank) / architecture / file_tree                                       |
| `structural_search` | read  | Code-shaped pattern with metavariables                                                            |
| `status`            | read  | Index state, per-language level ([0005](0005-language-tiers-deep-and-breadth.md)), epoch, pending |
| `settle`            | read  | Wait until reanalysis catches up; returns new epoch and changed files                             |
| `edit_symbol`       | write | Symbol-addressed edit; `apply` defaults false; rejects edits that add parse errors                |
| `rename`            | write | Certain edits; refuses on candidates ([0010](0010-uncertain-resolution-candidate-edges.md))       |

Contract rules:

- **`explore` output is byte-compatible with codegraph's layout**: blast-radius line
  ``- `Name` (path:LINE) — N caller(s) in `a`, `b` +K more; tests: `t` ``; source
  blocks as ``**`path`**`` header + fenced `<lineNo>\t<text>` with `... (gap) ...`;
  budget tiers 13k / 18k / 24k chars at 4 / 5 / 8 default files. Pinned by goldens
  plus a test that runs dz's own regexes over our output.
- **Tool names are ours, not aliases.** No `codegraph_explore` alias; dz switches
  names in its cutover PRs. Compatibility is the text, not the name.
- **Missing or unusable index ⇒ `isError: true`** with cause and fix. "Symbol not
  found" is a normal result with nearest matches.
- **Never block on indexing**: past the deadline (default 8 s) return partial results
  with state and `retry_after`.
- Every symbol line carries a handle ([0009](0009-symbol-key-and-wire-identity.md));
  non-`resolved` edges show provenance.
- Write tools are separate, carry destructive hints, and log an audit line.
- **CLI parity**: every read tool is also an `ulsp` subcommand with the same answer. Its text is
  its own since [0024](0024-what-one-point-zero-promises.md); `--json` is the script contract.
- Renaming or removing a tool, or changing `explore`'s layout, needs a superseding
  ADR. Adding a tool needs an amendment here.

## Amendment 2026-12-08 — `changes_since`, `trace_to_symbols`, `map` `unreferenced`

Plan 101 slice 21 (F5, F7, F8, F6). Two tools added, each answering a question no
existing tool can, in one call:

| Tool               | Kind | Purpose                                                                                                                    |
| ------------------ | ---- | -------------------------------------------------------------------------------------------------------------------------- |
| `changes_since`    | read | `epoch` → per-definition changes since then: added, removed, signature, body (keyed by symbol key, so a move is no change) |
| `trace_to_symbols` | read | `trace` (a pasted stack trace or crash log) → each in-workspace frame's enclosing definition, handle and callers           |

`map` gains the mode `unreferenced` (definitions with no static reference; never
"dead"), and `architecture` adds declared layer violations (`ulsp.toml [layers.*]`)
and docs drift — new behind parameters, defaults unchanged. CLI parity: `ulsp trace`,
`ulsp changes --since <snapshot>` (the CLI has no epoch history: a snapshot is its
baseline), `ulsp map --mode unreferenced`, `ulsp check-layers`, `ulsp check-docs`.

Rejected: folding a stack trace into `explore`'s query (it would change `explore`'s
layout for dz's parser) and a `dead_code` tool (the name promises what static
analysis cannot prove).

## Amendment 2026-12-22 — the arguments of 1.0

The tool names, `projectPath` and `explore`'s layout stay. What a call passes was settled before
1.0 freezes it (`stability.md`):

- **One declaration.** A tool declares its arguments once (`mcp::Argument`). The schema in
  `tools/list`, the check of every call and the defaults come from it, so every default is in the
  schema. `tests/engine/contract/golden/mcp_tools.json` records the result.
- **One name for a guess**: `allow_heuristic`, in `rename` too (it was `include_candidates`).
  `symbol` takes `handle`; its second spelling `name` is gone.
- **`dedup` is off by default in `symbol`**, as it was in `explore`. Subagents share a session,
  and a compacted context forgets: "sent earlier" then names source the model does not have.
- **A filter that names nothing is refused.** `search` with an unknown `kind` or `lang` lists
  those there are; it used to answer "no matches", which reads as "no such symbol".
- **`status` takes `projectPath`** and then answers about that repository alone.
- **CLI parity is of answers, not of text**, and supersedes the bullet above: a script reads
  `--json` ([cli-json.md](../../engine/cli-json.md)), so the plain text of `ulsp search` need not
  be the tool's. `explore`, `map`, `sg`, `trace` and `changes` still print it.

## Amendment 2026-12-26 — the blast line of a type

An enum has no callers, and `0 callers proven` of one that forty functions name reads as unused.
So the line of a type tells who names it: ``1 caller in `a`, 2 references in `b` `` where some code
makes one, ``2 references in `b` `` where none does, `0 references proven, unexplained: …` with
neither. dz's parser reads all three: with a caller, its list of files goes on through the
references; without one it has none, as it had of `0 callers`. `dz_format_test.cpp` holds that.

## Amendment 2026-12-28 — what a line says again

While files were pending, each of seven symbols said in a sentence of its own that the same 2,170 files
were not read. So a line whose `unexplained:` or `tests:` part would repeat the last one above it reads
`as above` there, and the heading of a list of uses says once what all its guesses have in common. The
definition, the callers and their files stay on every line: that is what dz reads
(`dz_format_test.cpp`).

## Consequences

- dz cuts over by changing names and command, not parsers; shadow mode can diff
  answers line-for-line.
- `explore` must stay good enough alone; most effort goes there, not into new tools.
- The codegraph layout constrains `explore`'s format even where a better one exists;
  improvements ship in other tools or behind new parameters with unchanged defaults.

## Alternatives rejected

- **Mirror codegraph's names (`codegraph_*`).** Two products answering to one name
  confuse every config during shadow mode, when both run side by side.
- **Alias both names.** A dual path forever, for a single consumer that is changing
  anyway.
- **JSON responses.** Agent-UX evidence favours text with `path:line`, and dz
  already parses text. `--json` exists on the CLI for scripts.
- **One tool per LSP request (hover, definition, references…).** Forces agents to
  compose many calls for one question; the opposite of spec §6.2.
- **Large tool catalogs (the closest rival ships 17).** codegraph's A/B and
  GitNexus both found extra tools do not change agent behaviour; each one is more
  surface to keep compatible.
