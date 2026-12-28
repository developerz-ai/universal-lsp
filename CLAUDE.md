# Universal LSP + graph-lite

Two products, one repo, both shipped from `main`, each under its own version, and one direction of
dependency. **Universal LSP** (Apache-2.0) is one C++ language server for many languages: stdio LSP + MCP +
batch CLI, tree-sitter parsing, native scope/type engines, Lua plugins, no external process. It runs on
**graph-lite** (MIT), an embeddable property graph: CSR storage, native traversal, mmap-friendly
persistence, a C ABI as its public surface. graph-lite depends on nothing. Scope: [`spec.md`](docs/spec.md).

**This repo is AI-first.** Agents write the code; humans review at the PR. **Agents are the primary client
too, editors the compatible one**: design request shapes for "what breaks if I change this" as much as for
hover-on-cursor.

## Response rules

- Execute. No preamble, no "I'll start by…", no restating the task.
- Lead with action or answer. Reasoning after, only if non-obvious.
- Batch independent tool calls. Read several files at once, grep in parallel.
- Never speculate about code you have not read. Read first.
- Disagree when the user is wrong. State the correction, once.
- Terse. Fragments fine. Commands, paths and code stay exact.
- End summary: 1–2 sentences.

## Rules

The long form, with reasons: [`working-here.md`](docs/standards/working-here.md).

| Rule | Means |
|---|---|
| **Own the outcome** | Never ask what the code, the docs or a measurement can answer. Pick the best option, say why in one line, go on. Stop only for a one-way door. |
| **Cause before fix** | Explain the failure from evidence before you change anything. A test that fails once in 300 runs is a bug you have not understood, not noise. |
| **Fix it now, in the shape that lasts** | Where every caller goes through, not where it hurt. |
| **One bug is a class of bugs** | Name the class, search for its siblings, fix them all, leave the guard that stops the next one. |
| **See it before it happens** | Two at once · killed half way · input 100× larger, empty or hostile · the file changes while it is read · disk full · data of an older version · macOS, Windows, static musl. Test what can happen; say in one line what you leave. |
| **Try to prove yourself wrong** | Break the code on purpose and watch the new test fail. Read the whole output, not its tail. Measure before saying faster, and after. |
| **Say what you found** | The risk nobody asked about, the claim in a doc that is false, the limit that remains. |
| **Fail fast, loudly** | Invalid config throws; it never silently degrades. Validate at the seam where the bad value enters. Errors name the value, the seam, and the fix; one seam per invariant. |
| **Simplicity** | Minimum code that solves the stated problem: no speculative abstraction, no config knob nobody asked for, no error handling for impossible cases. An interface when the SECOND implementation actually arrives. |
| **Surgical** | Every changed line traces to the request. No drive-by reformatting. Match surrounding style. |
| **TDD, verifiable done** | Convert the task to a command that proves it. Write the failing test, then the code. Bug → reproducing test first. Refactor → green before AND after. |
| **Ship the guard and the doc with the fix** | A test, an assertion at the seam, a `scripts/lint/` rule — in the SAME PR. |
| **Never ship a fix you know is wrong** | If the quick fix is chosen anyway, pin the known-bad behaviour with a test; never a bare `TODO`. |
| **One path, replaced completely** | No shims, no `v2` beside `v1`. Public contracts (the LSP surface, MCP tool names, the graph-lite header, the persistence format) are one-way doors; name them and think before shipping. |
| **RAII** for every lifecycle-heavy resource, **custom error types** | Never a bare `throw std::runtime_error`. |
| **Files ≤ 500 lines** | One file, one job. |

## Layout

| Path | What | Notes |
| --- | --- | --- |
| `graph-lite/` | The library. Own LICENSE, own version, own presets. | Must build standalone. |
| `engine/` | Daemon core: transport, sessions, scheduler, file-watch pipeline, Lua embedding, MCP front-end. | |
| `analysis/` | Translation layer: tree-sitter + plugin rules → graph-lite's generic API. | **The only place both vocabularies may meet.** |
| `plugins/` | One dir per official language, Lua rule files. | Community plugins live elsewhere. |
| `daemon/` `cli/` | Thin entrypoints. Wiring, no logic. | |
| `tests/` `docs/` | Mirror the same boundaries. | `docs/graph-lite/` reads as if standalone. |
| `scripts/` `bin/` | Bun-TS automation: the gate, the change detector, the guards; thin shims over it. | |

C++20, no Boost; CMake presets only, never a hand-rolled `cmake` invocation that a preset covers; GoogleTest; Bun + TypeScript for repo automation only. [The stack with its constraints](docs/standards/working-here.md#stack).

## The loop

Run the tightest tier that answers your question. What each runs, and why: [`dev-loop.md`](docs/standards/dev-loop.md).

| After | Command | Runs | Takes |
| --- | --- | --- | --- |
| an edit | `bin/check --files <paths>` | format + guards for those files | seconds |
| a slice, before a push | `bin/check --changed` | the script tests it needs; for C++ the dev build and suite | seconds; C++ minutes |
| — | the PR's CI | the affected lanes: sanitizers, clang-tidy, macOS, Windows | nothing here |
| before a release | `heavy bin/check`, then `bin/check --deep` | everything; then fuzz, soak, TSan, ground truth, which no workflow runs | 17-47 min; hours |

Rust's ground truth never runs here, it executes a corpus project's build scripts: `rust-truth.yml`, at the tag.

For saved-index changes, run the no-fetch fixture and record the hosted replay with isolated A/B
and clean-target caches: [QA guide](docs/engine/qa.md#pinned-history-replay).

**Fail one, fix one.** Stop at the first failure, fix it, re-run only that command.
Never trust a piped exit code — `cmd | tail; echo $?` reports `tail`'s status.

## Commands

```bash
bin/setup                       # prerequisites → configure build/dev (.clangd reads its compile db)
bin/dev build [preset]          # build (dev | asan | release)
bin/dev test [regex]            # build + run the suite, just matching tests, or --rerun-failed
bin/dev worktree add <branch>   # a second branch, under .claude/worktrees/; --from <branch>: a workstream of it
bin/dev doctor [--fix]          # one row per thing that can drift; --fix quarantines merged worktrees
bin/dev remote '<command>'      # that command on a GitHub runner, on this checkout, edits too: all PUBLIC for good
bin/fmt                         # clang-format --write over tracked C/C++
bin/pr wait <N>                 # until CI and the review spoke; `ci <N>`: each failed job's digest
bin/pr threads <N>              # open review threads; --template f writes a replies file, `reply <N> f` answers
bin/pr merge <N> [--wait]       # squash-merge at the head, only when CLEAN with 0 open threads
bun run scripts/lint/index.ts   # repo guards only
bun test scripts/               # the guards' own tests + the change detector's
bin/dev help                    # everything else: asan, tsan, bench, run, clean, disk, bin/qa …
```

## Hard boundaries

These outrank instinct.

- Never spawn, proxy to or depend on another language server, binary, or network service
  at runtime. This is the product's whole thesis: a language degrades to fewer features when
  its plugin rules are thin, never because something is not installed.
- Never make graph-lite depend on anything in this repo: no include, no link, no concept name
  in its API, internals, tests or docs. Guards enforce it.
- Never put a C++ type, an exception, or a published struct layout in `graph-lite.h`. It is the
  contract, an ABI every binding pins: changing an entry point breaks them silently, at load time.
  `graph-lite.hpp` is a convenience on top ([ADR 0004](docs/architecture/decisions/0004-graph-lite-c-abi.md)).
- Never disable a guard, a warning (`-Werror` is on, no new suppressions), or a test to get green.
- Never introduce a feature flag or a second code path "for safety".
- Never commit a secret, a personal path, or a machine-specific value.
- Rejected for good: a query language for graph-lite, SQL recursive CTEs for traversal, TCP
  transport as a first-class feature, cross-session priorities, a distributed graph-lite.
  Before you propose one: [why](docs/standards/working-here.md#what-not-to-build).

## Preventive rules

Mechanism and cost of each: `docs/standards/working-here.md`.

- **A `Position` offset is UTF-16 code units on the wire and something else internally.** Convert at the boundary, negotiate `positionEncoding` at `initialize`, test astral-plane characters.
- **An incremental tree-sitter reparse is not guaranteed to equal a fresh parse of the same text.** Any incremental path needs a periodic full reparse as a safety net.
- **The occurs check is mandatory in unification, not an optimisation.** Without it the worker thread hangs.
- **A single save is not a single filesystem event.** Debounce with two parameters (max wait + resetting quiet period), then coalesce, then diff by content hash — mtime lies about renames.
- **Out-of-editor changes are the DEFAULT case here, not the exception.** An agent editing files on disk sends no `didChange` at all.
- **Background work for a file must be cancellable and superseded** the moment that file becomes interactively relevant.
- **`bun test scripts/` is not optional before pushing a workflow change.** `scripts/ci-parity.test.ts` is what keeps "green locally" meaning anything.

## Docs index — read before touching that area

| Read | Before |
| --- | --- |
| `docs/spec.md` | anything. It is the scope contract. |
| [`things-to-know.md`](docs/research/things-to-know.md) | designing a subsystem — it is the list of mistakes already paid for |
| [`graph-lite`](docs/graph-lite/README.md) · [`boundary`](docs/architecture/graph-lite-boundary.md) | touching `graph-lite/` |
| [`position-encoding.md`](docs/engine/position-encoding.md) | anything touching offsets, ranges or text |
| [`filesystem-changes.md`](docs/engine/filesystem-changes.md) | the watcher, debounce, or reindex scheduling |
| [`authoring.md`](docs/plugins/authoring.md) | writing or changing a language plugin |
| [`working-here.md`](docs/standards/working-here.md) | designing something, adding a dependency, questioning a rule |
| [`testing.md`](docs/standards/testing.md) | adding a test suite |
| [`code-style.md`](docs/standards/code-style.md) | the C++ conventions the linters do not encode |
| [`gotchas.md`](docs/gotchas.md) | you have a symptom and want the cause |
| [`releasing.md`](docs/engine/releasing.md) | a release, or a version number |
| [`docs/architecture/decisions/`](docs/architecture/decisions/) | reopening a settled design question |

Inherited conventions: `../gold-standards-in-ai/docs/` (a sibling checkout).

## Pull requests

- **Few and whole.** One agent's work is one PR (`/feature`). More than that is one integration branch, one
  worktree per workstream, one PR, then a release (`/large-work`): [`large-work.md`](docs/standards/large-work.md).
- An agent given a worktree commits on its branch there and does not push; one given none runs no git command
  that writes. Never `git stash`: one stack for every worktree.
- Branch `<type>/<slug>`: `feat/csr-storage`, `fix/utf16-surrogate-offset`. Commits conventional (`feat:`, `fix:`,
  `perf:`, `docs:`, `chore:`, `test:`, `refactor:`); the PR's title too, it becomes the commit and the changelog line.
- `Closes #N` in the body, for every issue it settles.
- Never push red: `bin/check --changed` first. Never merge before CI is green, and 0 checks registered is not
  green: wait for them.
