# Universal LSP + graph-lite

One C++ language server for many languages (Lua-declared plugins, no external
language-server processes), plus **graph-lite** — the embeddable graph library it
runs on. Both ship from `main`, each under its own version. Scope: [`spec.md`](docs/spec.md).

**This repo is AI-first.** Agents write the code; humans review at the PR.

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
| **Fail fast, loudly** | Invalid config throws; it never silently degrades. Validate at the seam where the bad value enters. Errors name the value, the seam, and the fix. |
| **Simplicity** | Minimum code that solves the stated problem. An interface when the SECOND implementation actually arrives. |
| **Surgical** | Every changed line traces to the request. No drive-by reformatting. Match surrounding style. |
| **TDD** | Write the failing test, then the code. Bug → reproducing test first. Refactor → green before AND after. |
| **Ship the guard with the fix** | A test, an assertion at the seam, a `scripts/lint/` rule — in the SAME PR. |
| **Never ship a fix you know is wrong** | Never silence a failing test, a warning, or a guard to get green. If the quick fix is chosen anyway, pin the known-bad behaviour with a test; never a bare `TODO`. |
| **One path, replaced completely** | No shims, no dual paths, no feature flags, no `v2` beside `v1`. Public contracts (the LSP surface, MCP tool names, the graph-lite header, the persistence format) are one-way doors; name them and think before shipping. |
| **RAII** for every lifecycle-heavy resource, **custom error types** | Never a bare `throw std::runtime_error`. |
| **Files ≤ 500 lines** | One file, one job. Guard: `scripts/lint/max-file-loc.ts`. |
| **No new warning suppressions** | `-Werror` is on. Fix the code, not the flag. |

## The project

Two products, one repo, one direction of dependency: **Universal LSP** (Apache-2.0: stdio LSP + MCP + batch CLI, tree-sitter parsing, native scope/type engines, Lua plugins) depends on **graph-lite** (MIT: embeddable property graph, CSR storage, native traversal, mmap-friendly persistence; **its public surface is a C ABI**, `graph-lite.h`), which depends on nothing.

**The doctrine that outranks instinct:**

- **No external processes at runtime** (hard boundaries, below). A language degrades to
  fewer features when its plugin rules are thin — never because something is not installed.
- **graph-lite knows nothing about this consumer.** No LSP concept in its API,
  internals, tests, or docs. Guards enforce it.
- **graph-lite's contract is C, not C++.** Every embedder binds `graph-lite.h` through an
  FFI; `graph-lite.hpp` is a convenience layered on top, never the other way around ([ADR 0004](docs/architecture/decisions/0004-graph-lite-c-abi.md)).
- **Agents are the primary client, editors the compatible one.** Design request
  shapes for "what breaks if I change this" as much as for hover-on-cursor.

## Layout

| Path | What | Notes |
| --- | --- | --- |
| `graph-lite/` | The library. Own LICENSE, own version, own presets. | Must build standalone: `cmake -S graph-lite -B build/x -G Ninja` |
| `engine/` | Daemon core: transport, sessions, scheduler, file-watch pipeline, Lua embedding, MCP front-end. | |
| `analysis/` | Translation layer: tree-sitter + plugin rules → graph-lite's generic API. | **The only place both vocabularies may meet.** |
| `plugins/` | One dir per official language, Lua rule files. | Community plugins live elsewhere. |
| `daemon/` `cli/` | Thin entrypoints. Wiring, no logic. | |
| `tests/` `docs/` | Mirror the same boundaries. | `docs/graph-lite/` reads as if standalone. |
| `scripts/` `bin/` | Bun-TS automation: the gate, the change detector, the guards; thin shims over it. | |

C++20, no Boost; CMake presets only, never a hand-rolled `cmake` invocation that a preset covers; GoogleTest; Bun + TypeScript for repo automation only. [The stack with its constraints](docs/standards/working-here.md#stack).

## The loop

Run the tightest tier that answers your question.

| Tier | Command | Scope | Budget |
| --- | --- | --- | --- |
| Tightest | `bin/check --files <paths>` | format + guards for those files | < 3s |
| Scoped | `bin/check --changed` | the affected subsystems, dependents included | < 30s |
| Full gate | the PR's CI; `bin/check` is its mirror | everything, sanitizers included | 17-47 min here |

**Do NOT run the whole of `bin/check` to push.** `--changed` is what a push needs; the rest, a
break elsewhere or under the sanitizers, CI finds on free machines while this one stays usable.
Run it here, through `heavy`, to reproduce a red job or before a release.

**Before a release: `bin/check --deep`.** Hours, and no workflow runs it. Never Rust's ground
truth here, it runs a corpus project's build scripts: `rust-truth.yml`, at the tag.

**Fail one, fix one.** Stop at the first failure, fix it, re-run only that command.
Never trust a piped exit code — `cmd | tail; echo $?` reports `tail`'s status.

## Commands

```bash
bin/setup                       # prerequisites → configure build/dev (.clangd reads its compile db)
bin/dev build [preset]          # build (dev | asan | release)
bin/dev test [regex]            # build + run the suite, just matching tests, or --rerun-failed
bin/dev asan                    # configure + build + test under ASan/UBSan
bin/stop                        # stop dev daemon, clear runtime sockets
bin/dev doctor [--fix]          # one row per thing that can drift; --fix quarantines stale worktrees
bin/check [--files … | --changed | --fast | --deep]
bin/fmt                         # clang-format --write over tracked C/C++
bin/pr threads <N>              # open review threads, counted; --template f writes a replies file to fill
bin/pr reply <N> <f>            # check every line of f, then reply to + resolve each thread (--dry-run)
bin/pr wait <N>                 # until CI and the review spoke: what is red, open threads, merge state
bin/pr ci <N>                   # each failed CI job's digest (tests, gate, compiler, perf rows); --rerun-failed
bin/pr merge <N> [--wait]       # squash-merge at the head, only when CLEAN with 0 open threads
bun run scripts/lint/index.ts   # repo guards only
bun test scripts/               # the guards' own tests + the change detector's
bun run scripts/help.ts         # the full catalog; `bin/dev help` adds tsan, bench, run, clean, deps, build-times
```

## Hard boundaries

- Never spawn, proxy to or depend on another language server, binary, or network service
  at runtime. This is the product's whole thesis.
- Never make graph-lite depend on anything in this repo — no include, no link, no
  concept name.
- Never put a C++ type, an exception, or a published struct layout in
  `graph-lite.h`. It is an ABI every binding pins; changing an entry point breaks
  them silently, at load time.
- Never disable a guard, a warning, or a test to get green.
- Never introduce a feature flag or a second code path "for safety".
- Never commit a secret, a personal path, or a machine-specific value.
- Rejected for good: a query language for graph-lite, SQL recursive CTEs for traversal, TCP
  transport as a first-class feature, cross-session priorities, a distributed graph-lite.
  Before you propose one: [why](docs/standards/working-here.md#what-not-to-build).

## Preventive rules (these bite before any symptom appears)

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
| [`docs/architecture/decisions/`](docs/architecture/decisions/) | reopening a settled design question |

Inherited conventions: `../gold-standards-in-ai/docs/` (a sibling checkout).

## PR conventions

- Branch: `<type>/<slug>` — `feat/csr-storage`, `fix/utf16-surrogate-offset`.
- Commits: conventional (`feat:`, `fix:`, `docs:`, `chore:`, `test:`, `refactor:`).
- One concern per PR. Cap ~110 changed files: automated review skips past a limit.
- `Closes #N` in the body. Plan slices group into PR batches (≤ 5 PRs/day, `docs/standards/pr-cadence.md`); one tracking issue per batch.
- Never push red: `bin/check --changed` first. Never merge before CI has run the whole gate.
- A PR with 0 checks registered is not a passing PR: wait for them.
