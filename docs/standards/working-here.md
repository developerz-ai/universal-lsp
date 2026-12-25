# Working here: the long form

`CLAUDE.md` is read in every session and holds the rules. This page holds their reasons, the
stack, the loop and what was rejected. Read it before you design
something, add a dependency or question a rule. Where the two differ, `CLAUDE.md` wins.

## How to think here

Work as the engineer who will own this code in three years. Decide, do it, report it.

- **Own the outcome.** Never ask what the code, the docs or a measurement can answer.
  Pick the best option, say why in one line, go on. Stop only for a one-way door.
- **Cause before fix.** Explain the failure from evidence before you change anything. A
  test that fails once in 300 runs is a bug you have not understood, not noise.
- **Fix it now, in the shape that lasts.** Where every caller goes through, not where it
  hurt. If the lasting fix is too big for today, do the part it would keep.
- **One bug is a class of bugs.** Name the class, search for its siblings, fix them all,
  leave the guard that stops the next one.
- **See it before it happens.** Before calling work done, ask what breaks when: two of
  these run at once · it is killed half way · the input is 100× larger, empty, or hostile
  · the file changes while it is read · the disk is full · an older version wrote the
  data · it runs on macOS, on Windows, in the static musl release. Test what can happen;
  say in one line what you leave.
- **Try to prove yourself wrong.** Break the code on purpose and watch the new test fail.
  Read the whole output, not its tail. Measure before saying faster, and after.
- **Say what you found, not only what you did**: the risk nobody asked about, the claim in
  a doc that is false, the limit that remains.

## Coding rules

- **Fail fast, loudly.** A crash on a bad assumption beats a wrong answer. Invalid
  config throws; it never silently degrades. Validate at the seam where the bad
  value enters, not three layers down.
- **Optimize for the next debugger.** Errors name the value, the seam, and the fix.
  One seam per invariant — one place to look, one place to fix.
- **Simplicity.** Minimum code that solves the stated problem. No speculative
  abstraction, no config knob nobody asked for, no error handling for impossible
  cases. Concrete first; introduce an interface when the SECOND implementation
  actually arrives.
- **Surgical.** Every changed line traces to the request. No drive-by reformatting.
  Match surrounding style.
- **Verifiable done.** Convert the task to a command that proves it. Bug →
  reproducing test first. Refactor → green before AND after.
- **TDD is the working method here**, not an aspiration. Write the failing test,
  then the code. This project has no UI to eyeball and no staging to poke: a test
  is the only thing that says "done".
- **Ship the guard with the fix.** A defect that can recur gets its mechanical
  guard — a test, an assertion at the seam, a `scripts/lint/` rule — in the SAME
  PR. Prose telling the next agent to be careful is a bug report against tooling.
- **Never ship a fix you know is wrong.** Say so in one sentence and take the right
  path. Never silence a failing test, a warning, or a guard to get green — the
  guard is the asset. If the quick fix is chosen anyway, pin the known-bad
  behaviour with a test; never a bare `TODO`, nobody greps those.
- **One path, replaced completely.** No shims, no dual paths, no feature flags,
  no `v2` beside `v1`. Public contracts (the LSP surface, MCP tool names, the
  graph-lite header, the persistence format) are the genuine exception — those are
  one-way doors; name them and think before shipping.

## The loop

**Do NOT reflexively run `bin/check`.** It configures five build trees (dev, dev-lite,
graph-lite standalone, release, asan), runs the suite twice, once under ASan + UBSan, and
clang-tidy on what the change reaches. The pull request's CI does that work; run it here to
reproduce a red job or before a release. A tool it lacks is named on its last line: that check
ran nowhere yet.

**Before a release: `bin/check --deep`.** Fuzzing, soak, TSan, SCIP ground truth, corpus
smoke. Hours, and no workflow runs them: nothing on GitHub runs on a schedule. Rust's ground
truth runs a corpus project's build scripts, so never here: `rust-truth.yml`, at the tag.

**What the scoped tiers do NOT see:** a break in an unaffected subsystem, and
anything only the sanitizer build catches. That is an acceptable trade _because_
the pull request's CI runs the sanitizers, and the full gate runs before a release.

## Stack

| Layer    | Choice                             | The non-obvious constraint                                                                                                                |
| -------- | ---------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------- |
| Language | C++20                              | No Boost; Asio standalone (ADR 0011). Everything else: stdlib + the pinned set in ADR 0011, fetched at configure time.                    |
| Build    | CMake ≥ 3.24 + Ninja, presets only | `dev` · `dev-lite` · `asan` · `tsan` · `fuzz` · `trace` · `bench` · `release`. Never hand-roll a `cmake` invocation that a preset covers. |
| Tests    | GoogleTest + CTest                 | System GTest if present, pinned fetch otherwise.                                                                                          |
| Memory   | arena / `std::pmr` on hot paths    | Which is exactly why ASan + UBSan run on every PR, not after the first mystery crash.                                                     |
| Parsing  | tree-sitter (C)                    | Grammars are authored in JS and compiled to C — a plugin-author build step, not a runtime dependency.                                     |
| Plugins  | Lua                                | Declarative rule tables + small pure callbacks. Callbacks get an instruction/time budget; a runaway one must not hang the daemon.         |
| Tooling  | Bun + TypeScript under `scripts/`  | Repo automation only. Ships in no binary.                                                                                                 |

## Code patterns

- **RAII for every lifecycle-heavy resource** — sessions, workspace state, worker
  pools, Lua interpreter states, graph handles. Construction acquires, destruction
  releases; that is also what makes the test fixtures cheap.
- **Custom error types, never a bare `throw std::runtime_error`.** A caught type
  is self-documenting; a string is not.
- **Files ≤ 500 lines.** One file, one job. Guard: `scripts/lint/max-file-loc.ts`.
- **Conversion at the protocol boundary only.** Internally the engine speaks one
  encoding; UTF-16 offsets exist at the wire and nowhere else.
- **No new warning suppressions.** `-Werror` is on. Fix the code, not the flag.

## Preventive rules (these bite before any symptom appears)

- **A `Position` offset is UTF-16 code units on the wire and something else
  internally.** Get the conversion wrong and the failure is a _panic on an emoji_
  in someone else's editor, months later — this exact bug shipped in a production
  Rust language server. Convert at the boundary, negotiate `positionEncoding` at
  `initialize`, and test astral-plane characters from the first commit.
- **An incremental tree-sitter reparse is not guaranteed to equal a fresh parse of
  the same text.** Documented, reproduced behaviour: spurious error nodes survive
  an edit. Any incremental path needs a periodic full reparse as a safety net,
  or diagnostics drift from reality with nothing to indicate it.
- **The occurs check is mandatory in unification, not an optimisation.** Unifying
  `T` with a type containing `T` without it recurses forever — it hangs the worker
  thread, and the symptom is "the editor stopped responding", not an error.
- **A single save is not a single filesystem event.** Reacting per raw event
  reindexes 3–5× per save. Debounce with two parameters (max wait + resetting
  quiet period), then coalesce, then diff by content hash — mtime lies about
  renames.
- **Out-of-editor changes are the DEFAULT case here, not the exception.** An agent
  editing files on disk sends no `didChange` at all. Anything that assumes
  protocol-level edit signals will simply not run for the primary user.
- **Background work for a file must be cancellable and superseded** the moment
  that file becomes interactively relevant. rust-analyzer had to retrofit exactly
  this after agent-driven reindexing made inlay hints visibly jump.
- **`bun test scripts/` is not optional before pushing a workflow change.**
  `scripts/ci-parity.test.ts` is what keeps "green locally" meaning anything.

## What NOT to build

| Rejected                                             | Why                                                                                                                                                                                                                                                                                      |
| ---------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Proxying to an existing language server              | Deleting that dependency IS the product. A "temporary" proxy would become the architecture.                                                                                                                                                                                              |
| A query language for graph-lite (Cypher/SQL/Datalog) | Not until real usage says which queries matter. A programmatic traversal API first.                                                                                                                                                                                                      |
| SQL recursive CTEs for traversal                     | Benchmarked 100×+ slower — relational engines cannot keep visited-set state across iterations. Traversal stays native.                                                                                                                                                                   |
| TCP/socket LSP transport as a first-class feature    | stdio is what every editor and agent harness actually spawns.                                                                                                                                                                                                                            |
| Cross-session priority/per-session scheduling        | Priorities and per-session shares stay rejected. Per-workspace fair queueing is built ([ADR 0023](../architecture/decisions/0023-per-workspace-fair-queueing.md)): the soak showed head-of-line blocking behind an indexing workspace, not an aggressive session, is what delays others. |
| Distributed / clustered / server-mode graph-lite     | Embedded, in-process, forever.                                                                                                                                                                                                                                                           |
| Feature flags                                        | N flags = 2^N states nobody has run. Use a config record with a schema and an owner, or ship one path.                                                                                                                                                                                   |
