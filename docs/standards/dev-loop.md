# The dev loop: which check to run when

Five minutes? The table, [Fail one, fix one](#fail-one-fix-one) and
[Sharing a machine](#sharing-a-machine-and-a-checkout). The rest is looked up. What CI runs and costs:
[ci.md](ci.md).

| Question                                   | Command                     | Cost                                              |
| ------------------------------------------ | --------------------------- | ------------------------------------------------- |
| did my last edit format + pass the guards? | `bin/check --files <paths>` | seconds                                           |
| does the C++ I changed compile?            | `bin/dev parse`             | seconds a file, no build                          |
| does this suite pass?                      | `bin/dev test <regex>`      | what it compiles, then seconds                    |
| may I push?                                | `bin/check --changed`       | a C++ change: 15 minutes of CPU                   |
| is the whole repo green here?              | `heavy bin/check`           | 17-47 min on every core; before a release         |
| can this be released?                      | `gh workflow run deep.yml`  | an hour on GitHub; `bin/check --deep` here, hours |

Answering an inner-loop question with an outer-loop command is the largest avoidable waste here: an
agent pays it on **every edit**. **As a workstream of a large work you run the first two rows and single script
tests, and [ask for the others](large-work.md#who-builds-the-coordinator-in-a-queue).**

- `bin/check --files` narrows every step to the paths; only the repo guards, and the few script tests that grep the
  tree, read all of it. A script brings the tests that name it or hold the list of what it imports.
- `bin/dev parse [files]` gives the changed C++ files to the dev build's compiler, with its flags and
  `-fsyntax-only`. A worktree that never built takes the flags of one that did, a new source those of its directory. A
  header goes through its own source, or one that includes it, and it says how many others do: those, a missing symbol and what
  the optimizer warns of are a build's to find. Of a deleted header, a source that still includes it is read. Where that compiler is gcc and clang is installed, clang reads each file
  too: the runners and the release build with it, and it refuses things that gcc takes.
- `bin/check --changed` formats and lints what changed, committed, uncommitted and untracked, and runs the
  script tests that can tell something of it: all of them for a script, a workflow, a document or the
  build, and for C++ and plugin rules the few that read those (`READS_PRODUCT` in `scripts/lib/narrow.ts`). When
  the change reaches what is built, it then builds the dev tree and runs its **whole** suite.
- `bin/check` adds a graph-lite of its own, dev-lite, release and asan trees, and the suite again under ASan and
  UBSan. No push needs it: the pull request's CI runs the affected lanes, on machines that cost nothing. It is
  for a release, or to reproduce a red job.

Every `bin/check` run writes its full output to a file of its own, `tmp/check/<start>-<pid>.log`, and prints
the path. Read that, not a redirect into a shared directory: agents that redirected into one file name read
each other's verdicts.

## Fail one, fix one

Stop at the first failure, fix it, re-run **only that command**. `bin/check` prints it, and the one that goes on
from there: `bin/check --from <step>`. The steps before it ran on the tree before your fix, so such a run never
counts as the gate and says so.

A build goes on to twenty errors: fix all it names. It prints only what fails, so nothing has to be cut with
`tail`. Never trust a piped exit code: `cmd | tail; echo $?` reports `tail`'s status.

A test that fails its "per-test CPU budget" is reported with its CPU time and the machine's load. Little CPU
under a high load is the machine, not the test. The limit does not move.

## Sharing a machine, and a checkout

**One build at a time in a repository, over all of its worktrees.** A build and a suite take every
core each. Ten worktrees that built at once (2026-12-28) lost 64% of the machine to its host, and
indexed Rails in 385 s, which takes 21 alone. So what compiles or runs a suite under `bin/dev` and
`bin/check` waits for its turn (`scripts/lib/build-turn.ts`), and says for whom and what else there is:

```
!  one build at a time in this repository: it is the turn of pid 4121 (bin/dev test in wip-cold-index), for 2 min. Waiting; Ctrl-C to stop.
   Not here, and now: bin/dev remote 'bin/dev test ^engine_mcp'
```

Ctrl-C or a `timeout` ends everything the command started. Who goes next is chance, not order. `bin/check` gives its turn back after each tree, `bin/dev run` before
the program starts. Alone, it says when the machine is busy with something else. A bare `cmake --build`
and another clone take no turn, and a CI machine has nobody to wait for.

**One writer per build tree** (`scripts/lib/tree-lock.ts`), in the same way. The kernel drops both locks when
their holder dies, so nothing is ever left to delete. Windows has neither: one build at a time is up to you. A bare
`cmake --build` or `ninja` in a tree that builds overwrites its objects, and the failed link that follows is not
a defect in your change.

**Workers follow memory, not cores**: the tightest cgroup cap, else the machine's RAM less 1 GiB
(`scripts/lib/mem-budget.ts`). `bin/check` prints the plan first. What you set always wins:

```bash
ULSP_MEMORY_BUDGET_MIB=8192 bin/check
CMAKE_BUILD_PARALLEL_LEVEL=4 CTEST_PARALLEL_LEVEL=4 bin/dev test
```

**When this machine is too slow or too busy, borrow one.** `bin/dev remote` runs one command on a GitHub
runner (4 cores, Linux), on your commits and uncommitted changes, with main's compiler cache:

```bash
bin/dev remote "bin/dev test '^engine_mcp'"        # in the background: it takes minutes
bin/dev remote --preset release 'bin/dev build release && cp build/release/ulsp "$OUT/"'
```

It exits as the command did, and what that wrote to `$OUT` is in `tmp/remote/<run>/`. The next run from
the branch starts with the objects of this one. `--commit <branch>@<sha>` runs that commit and nothing
of the checkout.

`bin/dev profile-release` goes the same way, and takes [the profile](../engine/releasing.md#the-profile) of
the release binary on a runner of each system.

**A list of them, for several branches at once**: `bin/dev prove <file>` runs each line on a runner of its
own, eight side by side, and says in a line how it ended and which tests ran, with the digest of what is red.
`!` marks a commit that has the test and not the fix: a test of it has to fail. A build that broke, a regex that
selects nothing, tests that were all skipped and a failure behind `|| true` prove neither.

```
wip/warm-latency 1a2b3c4 bin/dev test '^engine_mcp'
! wip/warm-latency 9f8e7d6 bin/dev test '^engine_mcp'
wip/type-paths 5c6d7e8 --preset release bin/dev build release && bin/qa corpus fetch fmt && ULSP_BIN=build/release/ulsp bin/qa scip fmt
```

**What goes is public, and deleting the branch, which it does at the end, takes nothing back**: your
commits that origin does not have, your uncommitted changes to files git knows, the command and its log.
It names them before it pushes. A file git does not know stays here until `git add`, an ignored one
always. What looks like a secret by its name or its text (`scripts/lib/looks-secret.ts`) stops it, in any commit
that would go. That check is a net: a password in a config file is yours to see in the list. It proves nothing
to CI, whose own run does.

When a suite waits for the disk beside another build and the machine has memory to spare,
`TMPDIR=/dev/shm bin/dev test` gives the tests a scratch directory in memory: 79-139 s, not 316-434.

## First 5 minutes

```bash
bin/setup                                    # tools, script dependencies, build/dev configured
bin/dev doctor                               # every row green, or the row says what to run; --fix does some
bin/dev test '^graph_lite_store_test\.'      # builds and runs one suite, by <target>.<Suite>.<Test>
bin/check --files <paths>                    # after each edit
```

A worktree of `bin/dev worktree add` needs no setup to read, write and run script tests in. Every script needs the
Bun of `.bun-version` or a newer one, and says so. On a mise-managed fleet box `bin/setup` selects it for itself;
for your shell, [CONTRIBUTING.md](../../CONTRIBUTING.md#fleet-setup-with-mise). No toolchain on the host? The
devcontainer (`.devcontainer/`) has everything `bin/check` runs. `bin/dev help` lists every command, `bin/dev <command>
--help` explains one.

## What the full gate holds besides

- **clang-tidy** (`bin/dev tidy --changed --enforced`): the checks whose findings fail a run
  (`WarningsAsErrors` in `.clang-tidy`), on the sources the change reaches. Without `--enforced` it prints
  the advisory ones too. A source costs about 17 s of CPU the first time and nothing until one of its inputs changes;
  a widely included header reaches hundreds. The pinned 18 cannot read the C++ library of a much newer GCC: the
  driver takes the newest installed one that parses, or names the package. `--files <paths>` lints those without a
  build, as `bin/dev parse` reads them.
- **the Micro gate** (`scripts/perf/micro-estimate.ts`), when the change reaches a kernel. On the pins'
  toolchain (`toolchain` in `bench/baselines/micro.json`) it fails as CI would. On another compiler it measures
  the kernels at the merge base and now, and only warns.

It names on its last line what this machine had no tool for.

## Speed budgets

Every check has to earn its seconds. A loop that runs over its budget is a bug to fix, not a cost to absorb.

| Loop                                      | Budget                     | What keeps it there                                                                                |
| ----------------------------------------- | -------------------------- | -------------------------------------------------------------------------------------------------- |
| Edit one `.cpp` → rebuild + run its suite | ≤ 5 s                      | ccache; low RAM: `bin/dev build dev-lite`, `bun run scripts/ctest.ts --preset dev-lite -R <regex>` |
| `bin/check --files`                       | ≤ 3 s                      | format + guards on those files, no build; the guards read the tree once for all of them            |
| `bin/check --changed`                     | ≤ 30 s                     | of a change that builds nothing; a C++ one adds the dev build and suite                            |
| Full `bin/check`                          | ≤ 10 min on 8 idle cores   | TSan and fuzzing stay out of it (`deep.yml`)                                                       |
| Cold `bin/setup` → green build            | ≤ 10 min on 4 cores / 8 GB | `dev-lite` on a box under 16 GB RAM, picked by hand                                                |
| A pull request's CI                       | p50 ≤ 6 min, p95 ≤ 11 min  | see [what CI runs](ci.md)                                                                          |

`bin/dev doctor --timings` runs the first three loops and judges each against
the number in this table (it reads the table, so edit budgets here). `bun run scripts/ci-minutes.ts` has
a day's CI minutes by job.

## What makes a build fast here

`cmake/BuildSpeed.cmake` uses `ccache` and `mold` (else `lld`) when found; `bin/dev doctor` has a row for each.

**The compiler cache is shared by every checkout and worktree of this repo**, 20 GB unless you chose a size
(`CCACHE_DIR` set: `$CCACHE_DIR/ccache.conf` counts, and not `~/.config/ccache/ccache.conf`). A fresh worktree's first
build is ~97% hits, precompiled headers included (`cmake/ccache.sh` says how, and compares two trees that should share
and do not). Two consequences:

- Paths in debug info, `__FILE__` and sanitizer reports are relative to the repo root. **Run gdb from the
  repo root**: a Debug build's debug info is in `.dwo` files beside the objects, found from there.
- A compile definition holding an absolute path (`-DFIXTURE_DIR="/home/…"`) makes that one translation unit
  miss in every other checkout.

**A Debug tree links shared libraries** (`cmake/LibraryType.cmake`): one edited engine file relinks one library and no
suite. A library that uses a symbol of one it does not link fails its own link, so a layer that reaches up shows at
once. Release, perf, bench and fuzz trees link statically: they ship, or are measured.

**Most of a compile is headers, most of them ours.** `ulsp_precompile(<target> <headers…>)` parses the ones nearly
every file includes once, for 25-43% off a file. Add one there only when most files of the target include it: an edit
to it rebuilds the target. The `release` preset, the published macOS binaries and clang-tidy compile without any of
it, so a file still has to include what it uses. An exception type that a public header throws has to be named in
`cmake/windows_pch_exceptions.hpp`; a test holds that.

When a build feels slow, measure before guessing:

```bash
bin/dev build-times 20       # the 20 slowest compiles in build/dev
bin/dev build-times --trace  # clang -ftime-trace: which headers cost the most
bin/dev disk                 # what holds the space, in every worktree, and what frees it
bin/dev clean [preset|--all|--stale]   # start over; ccache keeps the objects. --stale: unused for 7 days
```

**Everything inside a build tree goes with it, your own notes and files too.** What is under `build/` and no tree
CMake configured there stays, and is named. `bin/dev clean` does not touch directories in `/tmp`.

To reproduce a fleet gate failure, use separate clean checkouts of the exact base and candidate SHAs on the same
fleet image, with equivalent starting disk and cache conditions. Run `bin/setup` on each to select the pinned
tools, then run `./bin/check` from the beginning without `--fast` or `--from`. For each capture, name the revision
and fleet image, setup command and exit status, selected toolchain versions, resource limits and worker settings,
starting cache conditions, complete gate output and gate exit status. A resumed run or partial log never proves
the complete gate green, even when its last stage passed.
Record `bin/dev disk`, free blocks and inodes, available memory and machine load before the run, around release
and ASan, and at the first failure. Compare base and candidate only under equivalent resource conditions.
Archived Micro benchmark sources are scratch data and must stay outside the checkout, where test discovery cannot
reach them even if the build is killed. Only the count JSON belongs under `tmp/micro`.

When `ulsp` itself is slow, `bin/dev profile status` (any `ulsp` command line) counts the instructions each
function runs, under callgrind.

## Presets

- `dev`: debug, warnings as errors, tests. `bin/dev test [regex]`
- `dev-lite`: the same on a low-RAM box, `-Og -g1`. `bin/dev build dev-lite`, then
  `bun run scripts/ctest.ts --preset dev-lite`. Not `-O1`: gcc then warns of correct code in two allocation tests.
- `asan`: ASan + UBSan with clang, part of the full gate. `bin/dev asan`
- `tsan`: ThreadSanitizer; not in the gate, `deep.yml` runs it on the label `concurrency`. `bin/dev tsan [regex]`
- `fuzz`: clang, the libFuzzer targets under ASan + UBSan. `bin/dev fuzz <target>|graph-lite|all [secs] [--part 2/3]`; the targets are the
  `fuzz_*.cpp` under `tests/`
- `trace`: clang `-ftime-trace`, one JSON per object. `bin/dev build-times --trace`
- `bench`: Release with frame pointers. `bin/dev bench`, `bin/dev profile`
- `release`: what ships. `bin/dev build release`

The full gate configures the release smoke build with `cmake --preset release -DULSP_DEBUG_INFO=OFF`, just like CI.
This reduces static archive size without changing optimisation, targets, smoke checks or query cost checks. The
interactive `release` preset still defaults to `RelWithDebInfo` with debug info. CMake caches the gate's override in
`build/release`; to debug in that same tree, reconfigure it with `-DULSP_DEBUG_INFO=ON`. ASan keeps its line tables.

A daemon of a build you replaced: `ulsp daemon stop`, with the `XDG_CACHE_HOME` you gave it
([daemon.md](../engine/daemon.md)).

## Worktrees

A second branch in flight, or a workstream of a [large one](large-work.md), lives under
`.claude/worktrees/` of the main checkout:

```bash
bin/dev worktree add fix/utf16-surrogate      # the branch here, on origin, or new from main
bin/dev worktree add wip/a --from feat/b      # new, from another branch than main
bin/dev worktree list                         # each one, and whether somebody uses it
bin/dev worktree rm fix-utf16-surrogate --dry-run
```

`rm` moves the worktree to `.claude/worktrees-quarantine/` and then deletes only its build
trees, `node_modules/` and `.cache/clangd/` there, **with everything in them, notes
included**. It names each first. While a tracked file has changes it deletes nothing and only
moves. Commits, and changed, untracked and other ignored files are kept, and it prints the command that deletes
them for good. It refuses while the worktree is locked, a build runs in it, or a process works in it (the
last is checked on Linux only).

`bin/dev doctor` lists the stale ones: merged into `origin/main` and quiet for a week, part of a merged pull request
(as the branches of its workstreams are), or upstream deleted. `--fix` moves those that are clean **and** merged into the
quarantine, and prints why it kept the others. A workstream is one it always keeps: the pull request it went into
may have changed or reverted its work before it landed. Look, then `bin/dev worktree rm`.

## Dependencies: fetched once, at configure

Third-party code is not in the checkout. The first configure downloads every pinned archive
(`third_party/manifest.json`, sha256-checked) into the shared CPM cache, `$CPM_SOURCE_CACHE` or `~/.cache/CPM`, and
every later configure, build tree and worktree reuses it. No network at build or test time after that.

| Need                                   | Command                                        |
| -------------------------------------- | ---------------------------------------------- |
| prefetch everything, print the cache   | `bin/dev deps`                                 |
| prove the cache alone is enough        | `bin/dev deps --offline-check`                 |
| configure with downloads forbidden     | `cmake --preset dev -DULSP_DEPS_OFFLINE=ON`    |
| build one dependency from a local copy | `cmake --preset dev -DCPM_<name>_SOURCE=<dir>` |

A configure error naming a dependency names its URL and the fix; an incomplete cache entry of an interrupted
download is fetched again on the next configure.

## How "changed" is computed, and what it cannot see

`scripts/lib/affected.ts` is a pure function of the changed-file list, and the local `--changed` tier and CI's
`detect` job both read it: two descriptions of one rule would drift, and "green locally" stop meaning anything.
It maps files to owning subsystems, then fans out through the **one-way** dependency graph: a `graph-lite/` change
re-verifies engine, analysis, daemon and cli, an `engine/` change never graph-lite. A change to the build itself
(`CMakeLists.txt`, `CMakePresets.json`, `cmake/`, `third_party/`, `ci.yml`, a script a build lane runs) widens to
everything. Any other script, `bin/` or workflow change builds nothing.

`--changed` will not show what only the sanitizers, clang-tidy, gcc, a release build, macOS or Windows catch. The pull
request's CI has all of them but gcc's dev suite and, for code that names no system, macOS and Windows: `main` runs
those. Undocumented it would be a trap.
