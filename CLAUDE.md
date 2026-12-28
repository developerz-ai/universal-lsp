# Universal LSP + graph-lite

Two products, one repo, both shipped from `main`, each under its own version. **Universal LSP** (`ulsp`) is one C++
language server for many languages: stdio LSP + MCP + batch CLI, tree-sitter parsing, native scope and type engines, Lua
plugins, no external process. It runs on **graph-lite**, an embeddable property graph: CSR storage, native traversal,
mmap-friendly persistence, a C ABI. Scope: `docs/spec.md`.

Agents write the code, humans review at the PR. **Agents are the primary client too, editors the compatible one**: design
for "what breaks if I change this" as much as for hover-on-cursor.

## Answers

Execute: no preamble, no restating. Lead with the action or the answer. Terse; commands, paths and code exact. Batch
independent calls. Never speculate about code you have not read. Disagree when the user is wrong: the correction,
once. End in 1–2 sentences, or with the report your brief asks for.

## Rules

What they leave out, with reasons: `docs/standards/working-here.md`.

- **Own the outcome.** Never ask what the code, the docs or a measurement can answer. Pick the best option, say why in one
  line, go on. Stop only for a one-way door.
- **Cause before fix.** Explain the failure from evidence first. A test that fails once in 300 runs is a bug, not noise.
- **Fix it now, in the shape that lasts**: where every caller goes through, not where it hurt.
- **One bug is a class of bugs.** Name it, fix its siblings, leave the guard that stops the next one.
- **See it before it happens.** Two at once · killed half way · input 100× larger, empty or hostile · the file changes
  while it is read · disk full · data of an older version · macOS, Windows, static musl. Test what can happen; say in one
  line what you leave.
- **Try to prove yourself wrong.** Break the code on purpose and watch the new test fail. Read the whole output, not its
  tail. Measure before saying faster, and after.
- **Say what you found**: the risk nobody asked about, the false doc, the limit that remains.
- **Fail fast, loudly.** Invalid config throws, it never silently degrades. Validate where the bad value enters, one seam
  per invariant. An error names the value, the seam and the fix.
- **Simplicity.** The minimum that solves the stated problem: no knob nobody asked for, no handling of impossible cases, an
  interface when the SECOND implementation arrives.
- **Surgical.** Every changed line traces to the request, in the style around it.
- **TDD, verifiable done.** A command proves the task. The failing test first; a refactor is green before AND after.
- **Ship the guard and the doc with the fix**: a test, an assertion at the seam or a `scripts/lint/` rule, in the SAME PR.
- **Never ship a fix you know is wrong.** If it is chosen anyway, pin the bad behaviour with a test; never a bare `TODO`.
- **One path, replaced completely.** No shims, no `v2` beside `v1`. One-way doors, to name and think about first: the LSP
  surface, MCP names and arguments, `--json` fields, `graph-lite.h`, the persistence format.
- **RAII** for every resource with a lifecycle. **Custom error types**, never a bare `throw std::runtime_error`.
- **Files stay under 500 lines**, tests too: one file, one job.

## Where things are

- `graph-lite/`: the library, with its own license, version and presets. Must build standalone.
- `analysis/src/`: tree-sitter + plugin rules → graph-lite's generic API, **the only place both vocabularies may meet**.
  `extract/` facts of one file · `resolve/` who means whom · `types/`.
- `engine/src/`: the daemon core. `index/` the index and its questions · `mcp/tools/` · `lsp/` · `cli/` · `cache/` ·
  `session/` · `watch/`. `daemon/` and `cli/` at the root are thin entrypoints: wiring, no logic.
- `plugins/<language>/`: `plugin.lua` and `queries/*.scm`.
- `tests/`, `docs/`: mirror the same boundaries.
- `scripts/`, `bin/`: Bun + TypeScript, for repo automation only: the gate, the guards in `scripts/lint/`, `bin/qa`.

C++20, no Boost, GoogleTest. CMake presets only: never a hand-rolled `cmake` that a preset covers.

## The loop

The tightest tier that answers your question. What each runs and costs: `docs/standards/dev-loop.md`.

```bash
bin/setup                       # a fresh checkout: checks the tools, configures build/dev
bin/fmt [paths]                 # format them, whatever kind of file; alone: what differs from main
bin/check --files <paths>       # after an edit: format + guards, seconds
bin/dev test <regex>            # build and run the suites it selects, by <target>.<Suite>.<Test>
bin/check --changed             # before a push: the script tests it needs; for C++ the dev build and suite, minutes
bin/dev remote '<command>'      # on a GitHub runner, on this checkout, edits too: all PUBLIC for good
bin/dev worktree add <branch>   # a second branch, under .claude/worktrees/; --from <branch>: a workstream of it
bin/dev doctor [--fix]          # one row per thing that can drift, and its fix
bin/pr wait|ci|threads|merge <N>  # a pull request, from its CI to its merge
bin/dev help                    # everything else: asan, tsan, golden, profile, bench, clean, disk, bin/qa …
```

- **Subagents write code, the coordinator alone builds and tests.** As a subagent you run `bin/fmt`,
  `bin/check --files` and one `bun test <file>`, and nothing that compiles. Commit, ask the coordinator to
  `PROVE <branch> <sha>`, go on: `docs/standards/large-work.md`. Alone (`/feature`) you run your own.
- Builds and suites take turns, one at a time over all worktrees. When yours waits, or says that the machine is busy:
  `bin/dev remote`. Wall time is noise then: count instructions (`bin/dev profile`) or steps.
- A PR's CI adds sanitizers, clang-tidy, macOS or Windows where named; `main`: all, plus gcc.
  `heavy bin/check`, `bin/check --deep` (hours): for releases.
- **Fail one, fix one.** Stop at the first failure, fix it, re-run only that command. Never trust a piped exit code:
  `cmd | tail; echo $?` reports `tail`'s status.
- Cloned projects are data: run none of their code. An `ulsp` you try gets its own `XDG_CACHE_HOME`: the daemon in use
  is the user's.

## Hard boundaries

These outrank instinct.

- Never spawn, proxy to or depend on another language server, binary or network service at runtime. That is the product's
  whole thesis: a language has fewer features when its rules are thin, never because something is not installed.
- Never make graph-lite depend on anything in this repo: no include, no link, no concept name in its API, internals, tests
  or docs. Guards enforce it.
- Never put a C++ type, an exception or a published struct layout in `graph-lite.h`. Every binding pins that ABI: a changed
  entry point breaks them silently, at load time (ADR 0004).
- Never disable a guard, a warning (`-Werror` is on, no new suppressions) or a test to get green.
- Never introduce a feature flag or a second code path "for safety".
- Never commit a secret, a personal path or a machine-specific value.
- Rejected for good, and why in `docs/standards/working-here.md`: a query language for graph-lite, SQL recursive CTEs for
  traversal, TCP as a first-class transport, cross-session priorities, a distributed graph-lite.

## Before any symptom

- **Out-of-editor changes are the DEFAULT case.** An agent that edits files on disk sends no `didChange` at all.
- **A save is not one filesystem event.** Debounce (max wait + resetting quiet period), coalesce, then diff by content
  hash: mtime lies about renames.
- **A `Position` offset is UTF-16 on the wire and something else inside.** Convert at the boundary, negotiate
  `positionEncoding` at `initialize`, test astral-plane characters.
- **An incremental tree-sitter reparse may differ from a fresh parse of the same text**: any incremental path needs a
  periodic full one.
- **Background work for a file is cancelled and superseded** the moment that file becomes interactive.
- **The occurs check is mandatory in unification.** Without it the worker thread hangs.
- **`bun test scripts/` before you push a workflow change**: `scripts/ci-parity.test.ts` keeps "green locally" true.

## Read before you touch

- anything: `docs/spec.md`, the scope contract. A symptom: `docs/gotchas.md`
- resolving, extraction, a wrong or missing edge: `docs/analysis/README.md`, `docs/analysis/known-limits.md`
- a language plugin: `docs/plugins/authoring.md` (long: search it), `docs/plugins/schema.md`
- MCP tools, CLI verbs, the index on disk: `docs/engine/mcp.md`, `docs/engine/cli.md`, `docs/engine/cache.md`
- the watcher and reindexing: `docs/engine/filesystem-changes.md`. Offsets and ranges: `docs/engine/position-encoding.md`
- `graph-lite/`: `docs/graph-lite/README.md`, `docs/architecture/graph-lite-boundary.md`
- speed: `docs/engine/performance.md`. An answer on real code: `docs/engine/qa.md`
- tests: `docs/standards/testing.md`. C++: `docs/standards/code-style.md`
- a new subsystem or dependency: `docs/research/things-to-know.md`, mistakes already paid for. A settled question:
  `docs/architecture/decisions/README.md`
- a release, a version number: `docs/engine/releasing.md`. Inherited conventions: `../gold-standards-in-ai/docs/`

## Pull requests

- **Few and whole.** One agent's work is one PR (`/feature`). More is one integration branch, one worktree per workstream,
  one PR, then a release (`/large-work`, `docs/standards/large-work.md`).
- An agent given a worktree commits on its branch there and does not push; one given none runs no git command that
  writes. Never `git stash`: one stack for every worktree.
- Branch `<type>/<slug>`: `fix/utf16-surrogate-offset`. Commits and the PR's title are conventional (`feat:`, `fix:`,
  `perf:`, `docs:`, `chore:`, `test:`, `refactor:`): the title becomes the commit and the changelog line. `Closes #N` in the
  body, for every issue it settles.
- Never push red: `bin/check --changed` first. Never merge before CI is green, and 0 checks registered is not green.
