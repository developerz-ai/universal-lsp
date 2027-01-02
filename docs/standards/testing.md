# Testing

Tests are how an agent verifies its own work. This project has no UI to eyeball
and no staging to poke — a test is the only thing that says "done".

**TDD is the working method**, not an aspiration: failing test, then code.

## The pyramid

| Kind        | Hits                                          | Speed target               | Where                                      |
| ----------- | --------------------------------------------- | -------------------------- | ------------------------------------------ |
| Unit        | pure logic, no I/O                            | < 3s per file, < 10s suite | `tests/<subsystem>/`                       |
| Property    | generated inputs, asserted invariants         | as needed                  | same                                       |
| Fuzz        | malformed/adversarial input                   | runs long, separately      | persistence, protocol decode               |
| Golden-file | a plugin's output vs a checked-in expectation | fast                       | `tests/plugins/<language>/`                |
| Integration | the daemon end to end over a real socket      | minutes OK                 | `tests/engine/`, CTest label `integration` |

## Registering a suite

Use the `ulsp_add_test` helper in `tests/CMakeLists.txt` — never `add_executable`
plus a hand-written `add_test`. A suite registered by hand is a suite that
eventually stops being run and nobody notices, because green is green.

```cmake
ulsp_add_test(graph_lite_traversal_test
    SOURCES traversal_test.cpp
    LINK    graph-lite::graph-lite)
```

Name it after its subsystem (`graph_lite_*`, `engine_*`, `analysis_*`, `plugins_*`): the name is what
`bin/dev test engine` selects by. The scoped tier needs none, it runs the whole dev suite.

## A process for many tests

A suite's start costs more than most of its tests: it links, loads and compiles the queries of
the languages it needs. `bin/dev test`, `bin/check` and CI run what CTest lists through
`scripts/ctest.ts`, which puts neighbours of one suite in one process, about five seconds of
work in each (`scripts/lib/test-batches.ts`). CTest's list stays one entry a test, so names,
labels and `-R` select as they always did, and a plain `ctest` still gives each test a process.

- Each test keeps its own verdict and its own cost, which the suite records as it goes
  (`tests/support/test_record.cpp`). A crash or a hang (ten minutes without a test that begins or
  ends) is the failure of the test it happened in; those after it run in another process. A
  process that fails as it exits, as with a leak, has each of its tests run alone to find the one.
- A suite that passes is one line. A test that fails is named with what it printed, and one that
  passes in more than five seconds with what it took.
- `bin/dev test --rerun-failed` (`asan` and `tsan` too) builds and runs what failed last time, by
  name. A plain `ctest --rerun-failed` knows its own runs only, and runs all after one of these.
- **Leave the process as you found it.** What a test sets, it puts back in a destructor. A test
  that fails beside others is run again alone; `PASSES ALONE` in its message says that a
  neighbour left something behind, or that the test fails now and then.
- A suite that sets what the whole process has (environment, umask, directory, limits, signals),
  or tests a fresh process, takes `ISOLATED "<why>"` in `ulsp_add_test`: a process for each test.
  So does one that asks for the most memory its process has held, which a neighbour raises: that
  test would pass whatever its own work took (guard: `scripts/lint/peak-memory.ts`).
- `bun run scripts/ctest.ts --preset dev --shuffle 3` proves the others: every suite whole in one
  process, in three other orders. `deep.yml` runs it before a release.
- What a suite sets up for its tests (`SetUpTestSuite`, a function's static) is made once per
  process and counts for the first test that needs it.

## Sanitizers are part of the suite, not a special occasion

`bin/dev asan` (and the `asan` CI job) run everything under ASan + UBSan. This is
wired in from the first commit because the hot paths are arena/`std::pmr`
allocation and CSR indices, where a use-after-free reads as a _wrong answer_
rather than a crash — the exact bug class that survives a green test run.

The `asan` preset pins clang: only clang has `-fsanitize=function`, which catches a
callback called through an incompatible function type (a grammar scanner did, #121).
GCC still builds and tests every PR's `release` tree and the `dev` matrix on main.

In CI a suite is split by test binary (`scripts/lib/suite-shards.ts`): the ASan suite
across the jobs `ASan + UBSan (I/N)`, and, on a pull request with much to compile, the dev
suite and the macOS and Windows cells too. A shard builds the suites it owns and runs their
tests (`scripts/ctest.ts --preset asan -R '^(<suites>)(\.|_NOT_BUILT$)'`). Shard 1 also builds
everything no suite owns, and runs every test no other shard owns, by exclusion, so a
test the plan does not know (a bare `add_test`, a new suite) still runs; that is also why a
bare `add_test` may not run the binary of a gtest suite. Before its tests a shard lists them
and fails if a suite it owns registered none.

Which suites go together is decided by their measured time (`scripts/lib/suite-costs.json`)
and by what each binary is compiled from, read from the tree's `build.ninja`: those that need
the same objects share a shard, so fewer are compiled twice. Once `build/asan` is configured,
`bun run scripts/suite-shard.ts plan asan 5` prints which suites each shard owns. To rerun a
red shard locally, run its failing suite: `bin/dev asan '^analysis_resolve_test\.'`.
`scripts/lib/suite-shards.test.ts` checks, against ctest itself, that the shards select every
test exactly once.

A pull request's macOS and Windows cells leave out the suites under `tests/analysis/` and
`tests/plugins/`, which say the same on every system, but those in `PLATFORM_SUITES`: a suite
there whose code asks which system it runs on has to be in that list
(`scripts/ci-portability.test.ts`). The run on `main` has them all.

The preset compiles our code at `-O1` with line tables, as the sanitizers' documentation
advises: the checks are put in before the optimiser runs, reports still name file and line,
and a test costs a fraction of what it does at `-O0`. The `dev` suite stays at `-O0`.

A test that cannot say anything under one sanitizer says so where it is, with the reason: `#if` around
the test or its one assertion (`__SANITIZE_THREAD__`, which `cmake/Sanitizers.cmake` defines for the
Clang that does not; in graph-lite's tests `tests/graph-lite/sanitizers.h`), and `if(NOT ULSP_SANITIZE
STREQUAL "thread")` around a suite that does not link. Under ThreadSanitizer four of all 9,922 tests
failed (2026-12-28, 32 minutes on a runner), and each is marked: two bound memory, which its record of
each byte is over, one runs into the time a file may take, and one raises more Lua errors than clang's
runtime holds. So `bin/dev tsan` without a name is a run that can be green.

## Rules

- **Never `sleep()` in a test.** Inject the clock and drive it. A real wait tests
  the host's scheduler; under load it coalesces and the suite goes red for
  nothing, and then someone "fixes" it with a looser assertion that no longer
  means anything. If a test needs `sleep`, the code is missing a seam.
  Guard: `scripts/lint/no-test-sleep.ts`, with a path-pinned allowlist for the
  two waits that have no event (another process's state; the idle daemon's
  quiet window, which is the measurement).
- **Count the work, do not time it.** A time says who else was using the machine: at a load of
  30 on 8 cores, processor-time ratios that are 8 alone read 23 and 29, and a p99 was 6 ms or 190. What a time stood for can be counted, and is then the same on every run:
  - _how it grows_: `growth()`, the steps the code takes for eight times the input, against
    `linear` (`tests/support/steps.hpp`; `ulsp_count_steps()` in `tests/CMakeLists.txt` counts
    every source of the libraries the suite names, but the folders it leaves out by name). The
    count is of one build: a small inline function (`std::string_view::size`) is in it when the
    linker takes the copy of a counted source, and link order decides that. And what grows as it
    should hides some of what does not. So take a size whose growth is well away from the bound
    both with the fault and without it. Members in nested `#if`s, asked for one by one, grew 11.6
    or 12.6 at 250, by the build, against a bound of 12; the test has 1,000. One that is over
    the bound says on Linux which functions grew, the one with the most steps first;
  - _how soon it stops_: `AtStep` asks for the stop at any step of the work, and the steps
    after it are what still ran (`tests/analysis/stop_steps_test.cpp`);
  - _that a limit holds_: `HeldClock` (`tests/analysis/held_clock.hpp`) is what the time a file
    may take goes by: so much for each look at it, or what the test says. A limit of 20 ms on
    the processor's clock also stopped, beside a build, the file that must not be;
  - _whether it waited_: `thread_waits()` (`tests/support/waits.hpp`), or hold the work it must
    not wait for behind a `Gate` and ask (`tests/engine/core/gate.hpp`).

  How fast it is belongs to the benches ([performance](../engine/performance.md)). Break the
  code once to see the count fail. Guard: `scripts/lint/no-clock-budget.ts`, which pins the
  files that may read a clock, to give up on a hang or to print.

- **No test over 10 s of CPU in the dev build.** The slowest test bounds the
  suite's wall time: nothing splits it. `bin/check` and CI's build job run
  `scripts/test-budget.ts` over the run they just made: the CPU each
  test burned in it (user + system, every thread and reaped child) — wall time bounds no
  CPU, as a test on four threads burns four times it. A test over budget there
  is run again alone, up to three times, and judged by the least CPU it burns
  (another gate on the machine inflates a sample, never every one), with wall
  time only a 60 s hang guard: a test blocked on a loaded disk or core does not fail the gate, a
  test that burns 10 s always does. Not on Windows, which cannot count a child's
  CPU: the step refuses to run there. Over budget:
  make it cheaper (fake clock, smaller input whose size is not the property),
  or split it — a loop over every language or seed becomes a `TEST_P`, one
  ctest entry each. Only when the cost IS the property, name the test in
  `EXEMPT` (`scripts/lib/test-budget.ts`) with the reason.
- **Size the input to the property.** A depth property runs on a small thread
  stack, not a million nodes on the default one; a perf number that only means
  something in an optimised build gets its full size only there
  (`#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__)`).
- **Fake the outside, run the inside for real.** graph-lite's own storage in a
  graph-lite test: real. A filesystem watcher's kernel events: injected. Fakes,
  not mocks — a small real implementation beats a pile of call-shape assertions.
  A test that writes to a workspace which is loaded, or loading, needs a fake that
  reports the write (`rescan_watcher.hpp`, `fake_watcher.hpp`): `settle` reads what the
  watcher reports, so under a `NullWatcher` it passes only while it outruns the load.
- **Embarrassingly parallel.** No shared files, no fixed ports, no global
  singletons, no order dependencies. A test that only passes when it runs first is
  a bug in the test.
- **Assert observable state, never "it eventually settles".** A component
  configured to retry forever never fails; the test just hangs until the runner's
  timeout.
- **The guards have their own tests.** Every `scripts/lint/<rule>.ts` ships a
  `<rule>.test.ts` asserting it flags a bad sample _and_ passes a good one. A
  guard that silently matches nothing is worse than none — it looks green.

## QA: what runs where

Unit tests prove a function; QA proves the binary on real code
([plan 101 slice 22](../plans/2026/12/07/101-finish-engine-replace-codegraph/22-qa-strategy.md)).
Each layer has one home, cheapest first:

| Layer                                                                  | Runs where                                                     | When                                       |
| ---------------------------------------------------------------------- | -------------------------------------------------------------- | ------------------------------------------ |
| Unit, property, golden, sanitizers                                     | `bin/check` = CI (`ci.yml`)                                    | every PR, scoped by change                 |
| Repo tooling (`scripts/**/*.test.ts`, incl. `bin/qa`'s pure logic)     | `bun test scripts/` in `bin/check` and CI                      | every PR                                   |
| Query cost per indexed file (`scripts/perf/query-growth.ts`)           | `bin/check` = CI, release build                                | every PR that builds                       |
| Cost of ripgrep's index and of three answers (`answer-cost.ts`)        | `bin/check` = CI, release build; CI's compiler alone compares  | every PR that builds                       |
| Cost of each language's samples, of the static binary that ships       | `release-build.yml`, beside the last release                   | the rehearsal of a release                 |
| clang-tidy, the checks that can fail a run                             | `bin/check` = CI                                               | every PR, on what it reaches               |
| Micro kernels, instruction counts (`scripts/perf/micro.ts`)            | `micro.yml`; `bin/check` estimates it                          | a PR that reaches a kernel; every release  |
| Macro benches on the pinned corpora                                    | `perf.yml`                                                     | every engine release                       |
| Corpus smoke (`bin/qa smoke`) on the manifest's `deep` rows            | `deep.yml`, release build                                      | before a release                           |
| An index after a pull (`bin/qa pull`), four projects                   | `deep.yml`, release build                                      | before a release                           |
| SCIP ground truth (`bin/qa scip <repo>`), 6 languages, each gated      | `deep.yml`, release build                                      | before a release                           |
| SCIP ground truth, Rust: it runs the corpus project's build scripts    | `rust-truth.yml`, a disposable machine                         | every engine release, before it is built   |
| Soak (`bin/qa soak 30`)                                                | `deep.yml`, release build                                      | before a release                           |
| ulsp built with GCC 13, the oldest that is promised, and questioned    | `deep.yml`, release build                                      | before a release                           |
| TSan over the `concurrency`-labelled suites                            | `deep.yml` (`bin/dev tsan <regex>` for one)                    | before a release                           |
| Random saves (`scripts/random-saves.ts`), 18,000 of them               | `deep.yml`, dev build                                          | before a release                           |
| Fuzz, every libFuzzer target, 30 min each                              | `deep.yml` (`bin/dev fuzz <target>` for one)                   | before a release; crashes become seeds     |
| The suites that may differ on macOS and Windows                        | `ci.yml` `portability` (`native-build.ts … platform I/N`)      | a PR that names that system's code         |
| The whole suite on macOS (`native-build.ts --macos-dev`)               | `ci.yml` `portability`; `release.yml` `macos`                  | such a PR's merge to main; every release   |
| The whole suite on Windows (`native-build.ts --windows-dev`)           | `ci.yml` `portability`, `dev` preset on `windows-2025`         | main                                       |
| The five release binaries, smoked and installed (`install-smoke.ts`)   | `release-build.yml`                                            | a PR changing its recipe; every release    |
| Smoke on any repo, MCP session, codegraph differential, sandbox, evals | `bin/qa …` on a dev box ([docs/engine/qa.md](../engine/qa.md)) | before a perf/behaviour PR, before cutover |

Nothing under `bin/qa` is a PR gate: it needs the network, docker, codegraph or a
model CLI, and its timings are machine-noisy. **Nothing on GitHub runs on a schedule**
(`scripts/workflow-triggers.test.ts`): a check too slow for a pull request is a step of
`scripts/lib/deep.ts`, which `deep.yml` runs before a release and every release of the engine waits for;
one of graph-lite waits for its own fuzzers and thread check, a job of `release.yml`
([releasing.md](../engine/releasing.md#the-deep-checks)). One that needs
macOS or Windows runs in CI or at the release. A red deep run is a defect to triage,
never a run to retry. A QA failure that reproduces becomes a failing test in the
fixing PR (fuzz crash → seed, smoke crash → fixture, differential "ours wrong" →
golden).

## Commands

```bash
bin/dev test                    # build + whole suite
bin/dev test Position           # build and run only the suites a regex selects
bin/dev asan [regex]            # the same under ASan + UBSan
bin/dev golden [regex]          # rewrite golden files, list what changed; review the diff in the PR
bun test scripts/               # the repo tooling's own tests
```

The regex is ctest's, over `<target>.<Suite>.<Test>`, and ctest's is CMake's: no `\d`, `\w` or `{2}`, no lookahead.
There `\d` is the letter d, and such a regex found nothing after a build of everything. It is refused at once, with
what to write instead, and so is a `^name` that no `CMakeLists.txt` under `tests/` registers.
