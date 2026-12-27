# Working here: the long form

`CLAUDE.md` is read in every session and holds the rules. This page holds what they leave out: the reasons
that change how a rule is applied, the stack, and what was rejected. Read it before you design something,
add a dependency or question a rule. Where the two differ, `CLAUDE.md` wins.

Work as the engineer who will own this code in three years. Decide, do it, report it.

## What the rules leave out

- **Fix it now, in the shape that lasts.** If the lasting fix is too big for today, do the part it
  would keep.
- **Fail fast, loudly.** A crash on a bad assumption beats a wrong answer. Validate where the bad
  value enters, not three layers down: one place to look, one place to fix. Optimize for the next
  debugger.
- **TDD.** This project has no UI to eyeball and no staging to poke: a test is the only thing that says
  "done" ([testing.md](testing.md)).
- **Ship the guard with the fix.** Prose telling the next agent to be careful is a bug report against
  tooling.
- **Never ship a fix you know is wrong.** Say so in one sentence and take the right path. The guard you
  would silence is the asset. A `TODO` is one nobody greps.
- **One path.** A one-way door is the genuine exception to replacing completely, because somebody else's
  code is on the other side of it.
- **C++ and how it is written here**: [code-style.md](code-style.md). **Which check to run when, and what it
  costs**: [dev-loop.md](dev-loop.md). **More than one agent**: [large-work.md](large-work.md).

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
