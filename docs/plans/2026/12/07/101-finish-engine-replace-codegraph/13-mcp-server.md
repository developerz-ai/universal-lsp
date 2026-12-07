# 13 — MCP server: the agent surface

> Part of [overview.md](overview.md). Depends on: 07, 08, 10, 11, 12, 01 (ADR 0012). Blocks: 14, 21, 22, 26.
> Owner agent: `engine-dev`. Area: `engine/src/mcp/`, `engine/src/render/`, `tests/engine/mcp/`, `docs/engine/mcp.md`.
> Read first: research.md §agent-UX, gold-standards `docs/ai-agents/tools-and-mcp.md`, `mcp-write-safety.md`, `mcp-docs-for-agents.md`.

## Principles (each comes from evidence in research.md)

- **Few, task-named tools.** One primary `explore` that is enough on its own; a
  handful of others. Adding tools does not change agent behaviour; making the
  tool they already call good enough does (codegraph A/B, GitNexus).
- **Read-equivalent source.** Line-numbered verbatim source, so the agent does not
  need a follow-up Read.
- **Flat response size.** Default budget is tiered by repo size and capped under the
  host's inline limit (~25k chars). More is reached by paging, never by a bigger
  answer.
- **Handles.** Every symbol line carries a short reusable handle (`#a3f9c1`,
  derived from the ADR 0009 key). Every tool accepts a handle in place of a name.
- **Honest uncertainty.** Each edge shows provenance when it is not `resolved`.
  Freshness line: `epoch N · pending K files`. A missing or unusable index returns
  `isError: true` with cause and fix; dz contract #8 forbids success-shaped text
  here. "Symbol not found" is recoverable: return guidance plus the nearest matches.
- **Never block on indexing.** If a call would pass the deadline (default 8 s,
  under dz's 10 s), return partial results with state and a `retry_after`.
- **Session dedup** (Probe): within a session, a block already sent is referenced
  by handle, not resent (default on, `dedup:false` to disable).

## Tools (names are a public contract: ADR 0012 records them)

| Tool                | Kind      | Params                                                                                                                                | Returns                                                                                                                                                                                         |
| ------------------- | --------- | ------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `explore`           | read      | `query` (≤ 2000 chars: a bag of names or a question), `max_files` 1–20, `budget_chars`                                                | The dz-parsed text format (below): blast radius, relationships, flow among named symbols, source grouped by file, "not shown" continuation list                                                 |
| `search`            | read      | `query`, `kind?`, `lang?`, `path?`, `limit` 20, `cursor`                                                                              | Ranked `handle kind name path:line signature`                                                                                                                                                   |
| `symbol`            | read      | `handle \| name [file]`, `include_code`, `callee_signatures` (default on)                                                             | Body plus one-hop callee signatures inline, every overload of an ambiguous name. File mode: outline (signature-only, the repomix "compress" idea)                                               |
| `relations`         | read      | `handle`, `direction` (callers / callees / implementations / overrides / tests / imports / importers), `depth` 1–5, `limit`, `cursor` | Grouped by file, provenance-tagged                                                                                                                                                              |
| `impact`            | read      | One of `handles[]`, `diff` (unified diff text), `files_ranges[]`, `git_range`; plus `depth`                                           | Changed symbols → transitive dependents (certain first, candidate count), affected tests, risk class (fan-in × public API × untested). Multi-source batched BFS (DuckPGQ idea)                  |
| `path`              | read      | `from`, `to`, `max_hops`, `k` 1                                                                                                       | Call/import path(s) with an inline source line per hop                                                                                                                                          |
| `map`               | read      | `focus?` (paths/handles), `budget_chars`, `mode` (repo_map / architecture / file_tree)                                                | repo_map is personalised PageRank, signature-only, binary-searched to fit the budget (aider). architecture is communities, hubs, cycles, layer violations. file_tree replaces `codegraph_files` |
| `structural_search` | read      | `pattern` (code with `$X`, `$$$`), `lang`, `paths?`, `rules?` (inside/has/not)                                                        | Matches with enclosing-symbol handles                                                                                                                                                           |
| `status`            | read      | none                                                                                                                                  | Index state, per-language tier and coverage, counts, epoch, pending, watch health, memory                                                                                                       |
| `settle`            | read      | `epoch?`, `timeout_ms`                                                                                                                | Resolves once debouncing and reanalysis catch up; returns the new epoch, changed files and a diagnostics delta                                                                                  |
| `edit_symbol`       | **write** | `handle`, `op` (replace_body / replace_signature / insert_before / insert_after / delete), `text`, `apply` (default **false**)        | Preview diff. With `apply:true`: writes, reparses, and **rejects** the edit if new ERROR nodes appear (Serena idea, no external server)                                                         |
| `rename`            | **write** | `handle`, `new_name`, `apply` (default false)                                                                                         | Certain edits plus candidate list. **Refuses** when candidates are above 0, unless `include_candidates` (GitNexus)                                                                              |

Write tools are separate from read tools and carry read-only / destructive hints and
an audit log line (gold-standards write-safety). Every result follows the
gold-standards shape (`status`, `summary`, `next`) **inside** the text frame.
`explore` keeps the exact dz-parsed layout.

## `explore` text format (dz parses it: `developerz.ai packages/review/src/related-context.ts:373-460`, `packages/agent/src/repo-qa.ts:54`)

- Blast-radius lines: ``- `Name` (path/file.ext:LINE) — N caller(s) in `pathA`, `pathB` +K more; tests: `pathT` ``. Zero callers read `— 0 callers`. `Class.method` names are accepted.
- Source blocks: a header ``**`path/file.ext`** — …``, then a fenced block of `<lineNo>\t<text>` lines, with `... (gap) ...` between runs.
- Paths are repo-relative and contain `/`. Results are ranked. Budget tiers by indexed file count: 13k / 18k / 24k chars, with 4 / 5 / 8 default files (codegraph tiers, kept because dz is tuned to them).
- **Golden-pinned**: `tests/engine/mcp/fixtures/explore/*.txt`, plus a test that runs dz's two regexes (copied into the test as data, with their source cited) over our output.

## Files

`mcp/server.{hpp,cpp}` (JSON-RPC over yyjson: `initialize` with `instructions`,
`tools/list`, `tools/call`, cancellation, progress), `mcp/tools/*.cpp` (one file per
tool), `render/text_frame.{hpp,cpp}`, `render/budget.{hpp,cpp}` (estimator
`ceil(bytes/3.6)`, greedy score-per-token fill, explicit truncation marks,
continuation cursor), `render/source_block.cpp` (re-read from disk with a staleness
check: a drifted file is served whole or omitted, never mis-sliced),
`mcp/session.{hpp,cpp}` (dedup set, focus history feeding personalisation).

## Tests

- Golden output per tool on a fixture repo (multi-language).
- JSON-RPC conformance: malformed frames, unknown methods, cancellation mid-call, oversize params, concurrent calls.
- Budget invariants: never above the cap; the per-file cap is monotonic with repo size; truncation is always marked.
- Write tools: preview equals apply diff; an apply that would create ERROR nodes is refused and the file is untouched; rename refuses on candidates.
- Fuzz `fuzz_jsonrpc` (frames → server) under ASan.
- MCP Inspector smoke (manual, recorded in the PR) plus an automated stdio replay of `docs/engine/mcp.md` examples (gold-standards: CI replays every fenced call).

## Done when

- Every tool golden-tested; `explore` passes the dz-regex test; p99 end-to-end ≤ 50 ms for `relations` / `impact` depth 5 on the corpus (23).
