# Dev QA: `bin/qa`

Unit tests prove a function; `bin/qa` proves the binary on real code. It indexes
pinned real repositories, drives the CLI and an MCP session the way an agent does,
compares answers with codegraph, soaks a server, and checks the suite runs with no
toolchain. Design: [plan 101 slice 22](../plans/2026/12/07/101-finish-engine-replace-codegraph/22-qa-strategy.md).
Where each layer runs: [testing.md §QA](../standards/testing.md#qa-what-runs-where).

**Never in the gate.** It needs the network, docker, codegraph or a model CLI, and
its timings are machine-noisy. The nightly workflow runs the subset that needs none
of those extras.

**Never writes to a target repository.** Every command copies the repo's tracked
files (`git ls-files -co --exclude-standard`, or a walk that skips dependency dirs)
into a scratch dir under `$TMPDIR`, points `XDG_CACHE_HOME` there, and deletes it
when done. Local sibling checkouts are read, never written.

## Commands

| Command                               | Does                                                                                                                                                                                    |
| ------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `bin/qa corpus [list\|fetch [--pin]]` | The corpus in [`tests/corpus/manifest.json`](../../tests/corpus/manifest.json): GitHub tarballs pinned by commit + sha256, fetched into `~/.cache/ulsp-corpus` (`ULSP_CORPUS_DIR`).     |
| `bin/qa smoke [repo...]`              | `init` (time, peak RSS), `status`, no-op `sync`, one-file edit then `sync`, a query mix on the top-PageRank symbols; checks against [performance.md](performance.md).                   |
| `bin/qa mcp [repo]`                   | A scripted stdio session against `ulsp serve --mcp --no-daemon`: lifecycle errors, every tool with representative and bad arguments, cancellation, missing-index `isError`, EOF exit.   |
| `bin/qa diff-codegraph [repo]`        | Same questions to ulsp and codegraph (callers, callees, impact, search) for N sampled symbols; Jaccard over reached symbols and files, ours-only / theirs-only lists, timings.          |
| `bin/qa soak [minutes]`               | One runner-mode MCP process, concurrent clients, a seeded edit storm plus `sync`; RSS every 5 s. Flat RSS, zero protocol errors, p99 ≤ 300 ms.                                          |
| `bin/qa sandbox`                      | Every CTest test plus a `ulsp init` in a container with no compiler, git or network ([`tests/qa/sandbox/Dockerfile`](../../tests/qa/sandbox/Dockerfile)). Needs a full `bin/dev build`. |
| `bin/qa evals [--dry-run]`            | [`evals/`](../../evals) suites run through `claude -p` per arm (grep-baseline, codegraph, ulsp); tokens, tool calls, MCP adoption, wall time, answers.                                  |
| `bin/qa all [repo...]`                | Smoke on each repo (default: this repo, `../developerz.ai`, ripgrep), MCP on the first, the differential on the last. Writes `tmp/qa/<date>/all.md` — paste it into the PR.             |

A `repo` is a manifest name or a directory. Results land in `tmp/qa/<date>/` as JSON
(gitignored). `ULSP_BIN` picks the binary (default `build/dev/ulsp`; use a release
build for numbers you publish). Exit code 1 means a check failed; 2 is a usage or
setup error.

## Verdicts

Every check is `pass`, `fail` or `gap`. A **gap** is a number the engine does not
report yet (per-language parse errors in `status`, an `explore` tool) — the check
cannot run, and that is itself a finding, never a pass.

Budgets come from [performance.md](performance.md). A one-shot CLI question is a
cold process, so its budget is "warm restart → first answer ≤ 250 ms", not the
in-process query targets; the full-index budget is scaled by the copy's LOC.

Full-index time, init peak RSS and the on-disk index ratio are macro numbers, which
[performance.md §Gates](performance.md#gates) makes a trend, never an absolute gate. A
corpus with a smoke baseline (`bench/baselines/smoke/<repo>.json`, the
[`scripts/perf/gate.ts`](../../scripts/perf/gate.ts) format, its `corpus` the repo and
pin) is graded by that gate's rules: past the pinned tolerance fails, an improvement past
it asks for a re-pin, and the spec budget stays a hard ceiling whenever the pinned value
meets it. The budget a pin does not meet yet is printed in the detail, not hidden. Every
`nightly` row needs a baseline at its current pin (`scripts/qa/smoke.test.ts`), so a pin
bump re-measures; other targets keep the absolute budgets.

## The corpus

Fetched rows are pinned by commit **and** tarball sha256: a re-generated archive or
a moved tag fails `fetch` loudly. Bump a pin with `bin/qa corpus fetch --pin <name>`
and review the manifest diff, as for a vendored dependency. Local rows are sibling
checkouts of the main checkout (resolved from a worktree too); `self` is this tree.
Rows flagged `nightly` are what the nightly workflow smokes —
`scripts/ci-parity.test.ts` keeps the two in step.

## The differential

codegraph is a dev-time comparison point only: never a runtime dependency, never in
the gate. It runs on its own scratch copy because `codegraph init` writes
`.codegraph/` into the tree it indexes. Symbols are compared as `path#shortName`
(ulsp's `A::b` and codegraph's `b` meet at `b`) and as files. Every difference in
the JSON gets triaged — ours wrong, theirs wrong, or both acceptable — and an
"ours wrong" becomes a failing test before its fix.

## dz's `explore` regexes

`scripts/qa/mcp/explore-format.ts` holds dz's parser regexes copied as data, with
their source commit. When `explore` ships, `bin/qa mcp` runs them over its answer.
If dz changes them, re-copy in the PR that changes our output — never loosen ours.
