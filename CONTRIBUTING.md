# Contributing

Maintained by [developerz.ai](https://www.developerz.ai).

This repo is **AI-first**: agents write essentially all of the code, humans review
and steer. Everything below optimises for that — which also makes it a pleasant
repo for a human, because the same things matter (exact commands, fast feedback,
mechanical rules).

Read [`CLAUDE.md`](CLAUDE.md) before your first change. It is the contract.

## Prerequisites

| Tool                       | Why                                                   |
| -------------------------- | ----------------------------------------------------- |
| [Bun](https://bun.sh)      | the repo automation under `scripts/`                  |
| git                        | what changed, for every scoped check                  |
| CMake ≥ 3.24               | presets                                               |
| Ninja                      | the generator every preset uses                       |
| g++                        | the C++20 compiler: GCC 13+; Clang 18+ builds it too  |
| clang and clang++          | the `asan` and `fuzz` presets                         |
| clang-format-18            | the format gate; no other major is accepted           |
| llvm-symbolizer-18         | Linux symbolization tests; Ubuntu package `llvm-18`   |
| valgrind _(Linux)_         | the query-cost step of `bin/check`; `bin/dev profile` |
| clang-tidy-18 _(optional)_ | a step of `bin/check`; CI runs it regardless          |
| ccache, mold _(optional)_  | faster rebuilds and links                             |

`bin/setup` checks each of them; where `sudo` asks for no password and there is `apt`, it installs
the ones that are missing. For symbolization, it accepts `llvm-symbolizer` or a versioned
`llvm-symbolizer-18` through `llvm-symbolizer-22` already on `PATH`.

## Getting started

```bash
bin/setup          # prerequisites → configure build/dev (clangd reads it via .clangd)
bin/check          # the full gate — 17 to 47 minutes
bin/dev doctor     # one row per thing that can drift
bun run scripts/help.ts
```

`bin/setup` names anything missing and how to install it. If a step needs
knowledge that is not in the repo, that is a bug in our DX — file it.

### Fleet setup with mise

Run `bin/setup` from the checkout. If mise has the exact version in `.bun-version`
installed, setup prefers it over the default Bun on `PATH` before loading repository
scripts. Setup does not install Bun. Without that mise installation, supply Bun at
or above `.bun-version` on `PATH`.

Setup does not change the calling shell's `PATH`. For follow-up commands such as
`bin/check` or the Linux symbolization tests, select and verify the same installation
from the checkout root:

```bash
bun_home=$(mise where "bun@$(<.bun-version)") &&
  export PATH="$bun_home/bin:$PATH" &&
  bun --version &&
  bun test scripts/symbolize.test.ts
```

The reported Bun version should match `.bun-version`. On Linux, the test output
should show passing cases for separate symbols and for the release debug archive.

## The loop

| After            | Run                         | Cost  |
| ---------------- | --------------------------- | ----- |
| each edit        | `bin/check --files <paths>` | < 3s  |
| a slice compiles | `bin/check --changed`       | < 30s |
| before pushing   | the same                    |       |

Do **not** reflexively run the full gate — it configures five build trees (dev, dev-lite,
graph-lite standalone, release, asan) and runs the suite twice, once under ASan +
UBSan. Details and blind spots:
[`docs/standards/dev-loop.md`](docs/standards/dev-loop.md).

## Tests are not optional

TDD is the working method: failing test, then code. A bug fix starts with a
reproducing test; a refactor is green before and after. There is no UI to eyeball
and no staging to poke here — a test is the only thing that says "done".
Conventions: [`docs/standards/testing.md`](docs/standards/testing.md).

## The one rule that is enforced mechanically

**Dependencies flow `analysis → graph-lite`, never back**, and graph-lite never
learns the consumer's vocabulary. Two lint guards and a standalone-build CI job
enforce it. If a guard flags you, the translation belongs in `analysis/` — not in
an allowlist entry. Background:
[`docs/architecture/graph-lite-boundary.md`](docs/architecture/graph-lite-boundary.md).

## Pull requests

- Branch `<type>/<slug>`; conventional commits (`feat:`, `fix:`, `docs:`, …).
- **The PR title is a conventional commit**, checked by `pr-title.yml`. PRs are
  squash-merged, so the title becomes the commit on `main`, and those commits are
  what the release PR turns into the changelog and the next version: `feat:` a
  minor, `fix:` / `perf:` a patch, `!` after the type a breaking change. The body
  is the rest of that commit: a `BREAKING CHANGE:` said only in a commit of the
  branch reaches no changelog. Never edit a version number or a release section of
  `CHANGELOG.md` by hand ([releasing.md](docs/engine/releasing.md#cut-a-release)).
- Batch related work by area into at most five PRs per day, ~110 changed files
  max per PR — automated review skips past a limit, so an oversized PR gets the
  _least_ review. Ship a fix, its test, its guard and its doc in the same PR.
- One tracking issue per PR batch; `Closes #N` in the body.
- **A public name is a promise.** Tools, arguments, verbs, flags, exit codes, JSON fields,
  settings and plugin keys are listed in [stability.md](docs/engine/stability.md). Changing one
  is a `!` commit with a `BREAKING CHANGE:` footer and a line in its migration table; the
  contract goldens fail until you mean it.
- Budget and grouping policy: [`docs/standards/pr-cadence.md`](docs/standards/pr-cadence.md).
- **Never push red.** A PR with 0 checks registered is not a passing PR; wait for
  them to attach.
- Ship the guard with the fix: a defect that can recur gets its test or lint rule
  in the same PR.

## Adding a language

You do not need this repository. A plugin is a git repo of Lua rule files,
installed by URL and pinned to a commit — no approval, no central build step.
See [`docs/plugins/authoring.md`](docs/plugins/authoring.md), and
[what the plugin API promises](docs/engine/stability.md#plugins). The official
plugins live here only because they ship with the engine.

## Reporting

For a crash or wrong behaviour of `ulsp`, run `ulsp report` first: it writes the file to
attach, the form's address filled in, and a `gh issue create` command that files it ([what is in it](docs/engine/crash-reports.md)).

Bugs and features: the [bug report](.github/ISSUE_TEMPLATE/bug.yml),
[feature request](.github/ISSUE_TEMPLATE/feature.yml) and
[language plugin](.github/ISSUE_TEMPLATE/language-plugin.yml) templates. Security issues:
**do not** open an issue — see [`SECURITY.md`](SECURITY.md).
