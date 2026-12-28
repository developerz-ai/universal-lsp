# The dev loop — which check to run when

Two different questions wear the word "check", and answering the inner-loop one
with the outer-loop command is the largest avoidable waste of wall clock here —
an agent pays it on **every edit**.

| Question                                   | Command                     | Cost      |
| ------------------------------------------ | --------------------------- | --------- |
| did my last edit format + pass the guards? | `bin/check --files <paths>` | < 3s      |
| may I push?                                | `bin/check --changed`       | below     |
| is the whole repo green here?              | `bin/check`                 | 17-47 min |
| can this be released?                      | `bin/check --deep`          | hours     |

`bin/check` configures five build trees (dev, graph-lite standalone, dev-lite, release,
asan) and runs the suite twice, once under ASan and UBSan. No push needs it: before a release, or to
reproduce a red job, in the background. Alone, before the 2026-12-16 rework, it took about 17 minutes on 8 cores and 23 GB, and 40 to 47
on a machine shared with other builds; nobody has timed it since. An ASan suite at `-O1` and
lighter links cut its largest parts, clang-tidy adds to it once per worktree.

Every `bin/check` run writes its full output to its own file,
`tmp/check/<start>-<pid>.log` in this checkout, and prints the path. Read that,
not a redirect into a shared directory: several agents redirecting into one
fixed-name file read each other's verdicts.

`bin/check --files` with nothing but the paths is the fast tier because every step
is narrowed to them; only the repo guards read the whole tree.

`bin/check --changed` formats and lints the changed files, and runs the script tests that can
tell something of them: all of them when a script, a workflow, a document or the build changed,
and for C++ and plugin rules alone the nine that read those
(`READS_PRODUCT` in `scripts/lib/narrow.ts`). When the change reaches what is built, it then builds
the dev tree and runs its **whole** suite, not a part by subsystem: 15 minutes of CPU, so two or more
minutes on 8 cores. One suite is `bin/dev test <regex>`. With nothing changed since `origin/main` it
says so and stops. The full gate and CI run every step whole.

## Sharing a machine, and a checkout

**One writer per build tree.** `bin/dev` and `bin/check` lock `build/<preset>` while
they build or test in it (`scripts/lib/tree-lock.ts`). A second one waits and says
for whom:

```
!  build/dev is in use by pid 4121 (bin/dev test), for 2 min. Waiting; Ctrl-C to stop
```

The kernel drops the lock when its holder dies, so nothing is ever left to delete.
Windows has no such lock: there both commands warn, and one build at a time is up to you.
A bare `cmake --build` or `ninja` takes no lock: two of them in one tree overwrite
each other's objects, and the failed link that follows is not a defect in your change.

**One build at a time in a repository, over all of its worktrees.** A build and a suite take every
core each. Ten worktrees that built at once (2026-12-28) lost 64% of the machine to its host, and
indexed Rails in 385 s, which takes 21 alone. So what compiles or runs a suite under `bin/dev` and
`bin/check` waits for its turn (`scripts/lib/build-turn.ts`), and says for whom and what else there is:

```
!  one build at a time in this repository: it is the turn of pid 4121 (bin/dev test in wip-cold-index), for 2 min. Waiting; Ctrl-C to stop.
   Not here, and now: bin/dev remote 'bin/dev test ^engine_mcp'
```

Who goes next is chance, not order. `bin/check` gives its turn back after each tree, `bin/dev run` before
the program starts. Alone, it says when the machine is busy with something else. A bare `cmake --build`
and another clone take no turn, and a CI machine has nobody to wait for.

**Workers follow memory, not cores.** Both commands size ninja, the tests and the link
pool from the memory this process may use: the tightest cgroup cap, else the
machine's RAM less 1 GiB (`scripts/lib/mem-budget.ts`). The gate's other process
pools (clang-format, clang-tidy and the query-cost callgrind run) use the same
memory-derived `aux` count. `bin/check` prints the plan, including `aux`, first.
`bin/dev` gives ninja no load limit (`-l`): that counts the load of everything else on the
machine, and starves the build. Memory other worktrees take it cannot see: for four of them on
32 GB, give each its share, or set one level by hand; what you set always wins:

```bash
ULSP_MEMORY_BUDGET_MIB=8192 bin/check
CMAKE_BUILD_PARALLEL_LEVEL=4 CTEST_PARALLEL_LEVEL=4 bin/dev test
```

Each worktree keeps its own build tree and logs while reusing the compiler cache.
Ctrl-C or a `timeout` ends everything the command started.

**When this machine is too slow or too busy, borrow one.** `bin/dev remote` runs one command on a GitHub
runner (4 cores, Linux), on your commits and uncommitted changes, with main's compiler cache:

```bash
bin/dev remote "bin/dev test '^engine_mcp'"        # in the background: it takes minutes
bin/dev remote --preset release 'bin/dev build release && cp build/release/ulsp "$OUT/"'
```

It exits as the command did, and what that wrote to `$OUT` is in `tmp/remote/<run>/`. The next run from
the branch starts with the objects of this one. `--commit <branch>@<sha>` runs that commit and nothing
of the checkout.

**A list of them, for several branches at once**: `bin/dev prove <file>` runs each line on a runner of its
own, eight side by side, and says in a line how it ended, with the digest of what is red. `!` marks a
commit that has the test and not the fix: it has to fail.

```
wip/warm-latency 1a2b3c4 bin/dev test '^engine_mcp'
! wip/warm-latency 9f8e7d6 bin/dev test '^engine_mcp'
wip/type-paths 5c6d7e8 --preset release bin/qa corpus fetch fmt && ULSP_BIN=build/release/ulsp bin/qa scip fmt
```

**What goes is public, and deleting the branch, which it does at the end, takes nothing back**: your
commits that origin does not have, your uncommitted changes to files git knows, the command and its log.
It names them before it pushes. A file git does not know stays here until `git add`, an ignored one
always. It asks origin what its branches hold now and reads each other commit whole, its message and
every path it writes: what looks like a secret by its name or its text (`scripts/lib/looks-secret.ts`)
stops it. That check is a net: a password in a config file is yours to see in the list.

Each run takes one of the 20 jobs the org may run at once, and two from the same branch run side by side;
Ctrl-C ends one and its branch. It proves nothing to CI: a pull request's own run does
(`.github/workflows/remote.yml` saves no cache and reads only).

## First 5 minutes

```bash
bin/setup                              # prerequisites, then configures build/dev
bin/dev doctor                         # every row green, or the row says what to run
bin/dev build                          # first build compiles; later ones are ccache hits
bin/dev test graph_lite_store_test     # builds and runs one suite, by ctest regex
bin/check --changed                    # the tier to run after each slice
```

Every script needs the Bun of `.bun-version` or a newer one. The preload
(`bunfig.toml`, `scripts/lib/bun-version.ts`) rejects older versions before the
script runs. For standalone Bun, use `bun upgrade`. On a mise-managed fleet box,
`bin/setup` can select the installed pin for itself; follow the
[fleet setup instructions](../../CONTRIBUTING.md#fleet-setup-with-mise) to select it
in your shell before running the other commands.

clangd needs nothing else: the committed `.clangd` reads the compile database
`bin/setup` just wrote. No toolchain on the host? Open the repo in its devcontainer
(`.devcontainer/`): it builds `docker/ci.Dockerfile`, which has everything `bin/check` runs. (CI's jobs
run on GitHub's own `ubuntu-latest`.) `bin/dev help` lists every other command, `bin/dev <command> --help`
explains one.

## Before you push

`bin/check --changed`. The pull request's CI runs the affected lanes with sanitizers, clang-tidy,
macOS and Windows, on machines that cost nothing. The whole gate takes every core here for 17 to
47 minutes, from every agent that shares them, and adds one thing: a break outside the change's
reach. Before a release, or to reproduce a red job:

```bash
heavy bin/check            # the full gate, one at a time on this machine
```

It holds two checks that CI has too, and says so on its last line when this machine has no
tool for one:

- **clang-tidy** (`bin/dev tidy --changed --enforced`): the checks whose findings fail a run
  (`WarningsAsErrors` in `.clang-tidy`), on the sources the change reaches. Without
  `--enforced` the same command prints the advisory ones too, for a third more time.
- **the Micro gate** (`scripts/perf/micro-estimate.ts`), when the change reaches a kernel. On
  the pins' toolchain (`toolchain` in `bench/baselines/micro.json`) it compares with the pins
  directly, as CI does, and fails as CI would. On another compiler it measures those kernels
  at the merge base and now, moves each pin by the same ratio, and only warns: CI decides.

The pinned
clang-tidy 18 cannot read the C++ library of a much newer GCC, so the driver tries the
installed ones and takes the newest that parses (it prints which). When none does it stops
and names the package to install.

A source costs about 17 s of CPU the first time (measured: 11 files in 95 s with 4 workers
on a busy 16-core machine) and nothing after, until one of its inputs changes: the same
11 files took 8 s again, most of it finding the GCC. A change to a widely included header,
the build or `ci.yml` reaches hundreds of sources, once per worktree.

## When the tests wait for the disk

Beside another build, a suite can spend most of its time waiting for a disk it does not
need. Where `/tmp` is on that disk and the machine has memory to spare, give the tests a
scratch directory in memory:

```bash
TMPDIR=/dev/shm bin/dev test           # seen while other builds ran: 79-139 s, not 316-434 s
```

The whole suite passes there and held 0.3 GB at its peak with five tests at a time. It is
your choice, never the default: on a small machine that memory is what the compiler needs,
and the gate and CI keep saving to a real file system.

## Speed budgets

Budgets, not rituals: every check has to earn its seconds, and a loop that runs
over its budget is a bug to fix, not a cost to absorb.

| Loop                                      | Budget                     | What keeps it there                                                                                |
| ----------------------------------------- | -------------------------- | -------------------------------------------------------------------------------------------------- |
| Edit one `.cpp` → rebuild + run its suite | ≤ 5 s                      | ccache; low RAM: `bin/dev build dev-lite`, `bun run scripts/ctest.ts --preset dev-lite -R <regex>` |
| `bin/check --files`                       | ≤ 3 s                      | format + guards on those files, no build                                                           |
| `bin/check --changed`                     | ≤ 30 s                     | of a change that builds nothing; a C++ one adds the dev build and suite                            |
| Full `bin/check`                          | ≤ 10 min on 8 idle cores   | TSan and fuzzing stay out of it (`bin/check --deep`)                                               |
| Cold `bin/setup` → green build            | ≤ 10 min on 4 cores / 8 GB | `dev-lite` on a box under 16 GB RAM, picked by hand                                                |
| A pull request's CI                       | p50 ≤ 6 min, p95 ≤ 11 min  | see [What CI runs](#what-ci-runs-and-what-it-costs)                                                |

`bin/dev doctor --timings` runs the first three loops and judges each against
the number in this table (it reads the table, so edit budgets here). The rest are
timed where they run: `time heavy bin/check`, the CI run page, and
`bun run scripts/ci-minutes.ts` for a day's minutes by job. A miss is a defect.

## What makes a build fast here

`cmake/BuildSpeed.cmake` probes for two tools and uses them when found. Neither
is required; `bin/dev doctor` has a row for each.

| Tool             | Effect                                                    | Install                   |
| ---------------- | --------------------------------------------------------- | ------------------------- |
| `ccache`         | every preset compiles through it; a rebuild is cache hits | `sudo apt install ccache` |
| `mold`, or `lld` | replaces the default linker (mold first)                  | `sudo apt install mold`   |

**The cache is shared by every checkout and worktree of this repo.** The launcher
carries the ccache settings itself (`CCACHE_BASEDIR` = the repo root, no cwd in
the hash, depend mode), and `-ffile-prefix-map` keeps the absolute path out of
the objects, so a fresh worktree's first build is ~97% hits. Two consequences:

- Paths in debug info, `__FILE__` and sanitizer reports are relative to the repo
  root (`./tests/graph-lite/store_test.cpp`). **Run gdb from the repo root**: a Debug
  build's debug info is in `.dwo` files beside the objects, found from there. The test
  binaries carry none, which is what keeps 200 links short and the tree small.
- A compile definition holding an absolute path (`-DFIXTURE_DIR="/home/…"`) makes
  that one translation unit miss in every other checkout. Three do today.

**What is compiled with a precompiled header is shared by the header's text**: 765 of a dev
tree's 1,246 files. GCC writes its own memory into the header, another file each time it is
made, so after an edit in it, or a merge, each worktree compiled all of its users again. The
launcher (`cmake/ccache.sh`) writes `<header>.sum` beside it, which ccache reads in its place:
the compiler, the flags, and the SHA-256 of each file that went in, paths relative to the
checkout. The same edit in a second worktree: 16 of 16 users hit, 0.6 s each and not 23 s, where
none did. A header saved while it was compiled gets no sum and its users miss, so none gets an
object of another text. Each checkout compiles the five headers themselves (some 20 s of CPU each
in a fresh worktree): errors name files by the paths in them, and those of another worktree
send you there to edit. Two trees that should share and do not say why:

```bash
pch=build/dev/analysis/CMakeFiles/ulsp_analysis.dir/cmake_pch.hxx.gch.sum
diff $pch ../<other worktree>/$pch
```

**A Debug tree links shared libraries** (`cmake/LibraryType.cmake`): `ulsp_engine`,
`ulsp_analysis`, `ulsp_index` and the rest, the grammars in one `ulsp_grammars`, the vendored
code. Linked statically, each of some 150 test binaries held its own copy of all of it: 26 GB
a tree, and one edited engine file relinked every one. Shared, a tree is about 5 GB and the
edit relinks one library; no suite links again, because a binary depends on its own objects
only (`CMAKE_LINK_DEPENDS_NO_SHARED`). A library that uses a symbol of one it does not link
fails its own link (`-z defs`), so a layer that reaches up shows at once. A library calls its
own functions directly (`-Bsymbolic-functions`): through ELF's call table, tests that live in
the analysis cost 40% more. Release, perf, bench
and fuzz trees link statically: they ship, or are measured. `-DBUILD_SHARED_LIBS=OFF` gives a
static Debug tree.

**Most of a compile is headers, most of them ours.** `ulsp_precompile(<target> <headers…>)`
(`cmake/BuildSpeed.cmake`) parses the ones nearly every file includes once: `file_facts.hpp`
for the analysis, `index_snapshot.hpp` for the index, and per layer for the test suites
(`ulsp_test_pch`, `tests/CMakeLists.txt`). It takes 25-43% off a file. Add a header there only
when most files of the target include it: an edit to it rebuilds the target. The release build
and clang-tidy compile without any of it, so a file still has to include what it uses. On
Windows a file compiled so takes half the time, and one thing more is needed: clang loses the
copy constructor of an exception thrown in a precompiled header there, and an error handed
between threads was freed twice. `cmake/windows_pch_exceptions.hpp` names each type our headers
and the STL's throw, a test refuses a public header that throws another
(`scripts/pch-exceptions.test.ts`), and the Windows cells look into every object they compiled.
Links run at most one per 2 GB of RAM so a small box does not swap.

**The cache must hold every branch you build.** ccache's own default is 5 GiB, less than two
branches' trees: the launcher raises it to 20 GB for every build of this repo, a bare
`cmake --build` too, unless you chose a size. With `CCACHE_DIR` set, ccache reads
`$CCACHE_DIR/ccache.conf` and not `~/.config/ccache/ccache.conf`: a size written in the
latter then does nothing. `ccache --show-config | grep max_size` says which one counts.

When a build feels slow, measure before guessing:

```bash
bin/dev build-times 20          # the 20 slowest compiles in build/dev
bin/dev build-times --trace     # clang -ftime-trace: which headers cost the most
bin/dev clean [preset|--all]    # start over; ccache keeps the objects
bin/dev disk                    # what holds the space, in every worktree, and what frees it
bin/dev clean --stale           # trees and gate logs unused for 7 days
```

**Everything inside a build tree goes with it, your own notes and files too.** A build tree is
a directory directly under `build/` that CMake configured at that very path. One that was
moved or copied, and a `.removing-*` directory that a killed `clean` left, stays: `clean` and
`bin/dev disk` name it, and you delete it by hand. `--stale` knows a gate log by its first
line, `# bin/check log 1`; delete older ones in `tmp/check/` by hand once.
Nothing deletes directories in `/tmp` for you: `bin/dev disk` lists them.

When `ulsp` itself is slow, `bin/dev profile status` (any `ulsp` command line) counts
the instructions each function runs, under callgrind.

## What CI runs, and what it costs

`detect` decides once, from the commit's content (`scripts/lib/ci-plan.ts`, tested against
each kind of change), and every other job follows its outputs. Minutes are billed per job,
rounded up; nothing runs on a schedule.

| The run is for                             | It runs                                                                        |
| ------------------------------------------ | ------------------------------------------------------------------------------ |
| a docs-only change                         | detect, the guards, the script tests, the aggregate                            |
| a pull request that builds                 | + clang dev suite, 4 ASan shards, the release build, clang-tidy as needed      |
| … with most of the engine to compile again | the same in more jobs: 2 dev shards, 2 for macOS, one for objects              |
| … naming a Windows-only source             | + the suites that may differ there, on Windows, in 2 jobs                      |
| … naming code macOS runs differently       | + the same on macOS                                                            |
| … touching graph-lite                      | + Windows, and graph-lite standalone on both                                   |
| … changing how everything is built         | + both, and graph-lite standalone on both                                      |
| … changing how a release is built          | + `release-build.yml`, once per recipe: its five targets, ~105 machine minutes |
| its merge to `main`, same tree             | gcc dev suite, all of Windows, all of macOS if the PR ran it, and every cache  |
| any other push to `main`                   | everything, both compilers, clang-tidy on every source                         |
| a release PR, and its merge                | detect, the guards, the script tests, the aggregate                            |

Where the shortcuts come from, and what holds them:

- **A version bump builds nothing.** `scripts/lib/release-only.ts` compares both sides of every
  changed file: only the product's own version, on the lines release-please marks, may
  differ. The branch, author and title are not asked. `release.yml` then builds and runs the
  tag on every platform, and refuses it unless every commit under it, down to the last that
  CI built and tested, is green (`scripts/release/ci-passed.ts`).
- **A merge does not repeat its pull request.** A green run leaves an artifact named after the
  git tree it checked out and the base it tested it on. A squash merge onto that same base puts
  the same tree on `main` (29 of the 30 merges before 2026-12-16), and the push run then skips
  the lanes that already judged it. It believes only the last run of the PR that was merged as
  this commit, from its branch of this repository, over the push's own `before`: over another
  base the diff, and so the lanes the PR ran, differ (`scripts/lib/verified-tree.ts`). Any
  doubt runs everything.
- **Nor does the next push of a pull request repeat the last one.** Over the same base, only what
  differs from the tree of its newest green run asks for lanes (`scripts/lib/judged-tree.ts`): a
  script fixed after a green run builds nothing, and an engine source changed after a run that
  had macOS and Windows does not bring them again. The tree is made here again and must have the
  hash that run wrote down. A newer `main` merged in, a force push over that commit, or any
  doubt: the whole pull request counts. So it does when what plans or runs the lanes changed since:
  that green run says only that the lanes its own planner chose had passed. The
  pull request that brought this took 43 minutes and 8.2 of waiting for its first push, with
  macOS and Windows, and 27 and 5.4 for its next one, which broke one test of the engine.
- **What that costs: a later push can break macOS or Windows and stay green.** An engine source or
  a new test brings no cell of its own, also where the pull request had one before. Replayed over
  the pull requests of 2026-12-14 to 24: of 121 later pushes 82 had fewer lanes, and 2 of those a red
  Windows cell among the ones left out, once for a new test that failed on Windows alone. The push to
  `main` runs Windows whole, and macOS where the pull request named it, and is red there instead.
- **A branch that went into two bases proves and hands on nothing.** GitHub names a run by its
  head, not by its pull request, and one into another base ran the same commit with that base's
  code and `ci.yml`. So every pull request there was from the branch, open or closed, must have
  gone into the same base and never have changed it (`scripts/lib/branch-base.ts`). A stacked
  pull request is such a branch once the one below it merges: it starts from main's caches, and
  its merge runs every lane main has. A new branch gets both back.
- **The next push of a pull request starts from the last one's results**: compiled objects and
  clang-tidy verdicts travel as artifacts (`scripts/ci/handover.ts`), after a red run too. Each
  clang-tidy shard hands on its own verdicts; the first also carries the donor's.
- **What a push may hand on is cache entries, of commits the head still holds.** Forks give and
  take nothing, and neither does a pull request stacked on another's branch: a force push may
  have taken base commits that a donor compiled. A donor whose commit was pushed over is passed by
  (`scripts/lib/donor-runs.ts`), files are laid by the names of ccache's and clang-tidy's
  entries, and ccache reads no configuration from its directory (`CCACHE_CONFIGPATH`): a
  `ccache.conf` there can name a command to run. What is left: who can push to the branch can
  forge an entry's content, and so a green check of that pull request, from a commit that stays
  in its list. `main` skips the lanes a green pull request ran, but compiles its own objects, runs
  the gcc and Windows suites on them, and a release builds the tag from nothing.
- **`main`'s caches hold only `main`'s own work.** `handover.ts` refuses to fetch outside a
  pull request, so nothing a PR made reaches a directory `main` saves. A proven merge compiles
  its own objects (`fill`, which waits for the guards and which `Aggregate CI` does not wait for).
- **No lane starts before the guards and the script tests are green.** Two jobs side by side, about 40
  seconds. Waiting for the build as well would start the longest lane minutes later on every green run.
- **The shards of a suite do not compile the same object twice.** On a push with most of the engine to
  compile again, five ASan shards compiled 4,758 objects for 1,713 different ones, and that was the
  length of the run. Now each compiles its part of what several need, hands it to the others as an
  artifact of the same run, compiles what it alone needs, and takes theirs
  (`scripts/lib/shared-objects.ts`, `.github/actions/share-objects`). The release build, one job because
  its smokes are, gets half of its objects from the job `Objects (release 2/2)`. A part that does not come
  within two minutes costs its compile time and nothing else.
- **CI's objects carry no debug info** (`ULSP_DEBUG_INFO=OFF`; ASan keeps its line tables). It was 14% of a
  dev compile with clang, 30% with gcc and 21% of a release one, and most of the 2 GB of gcc's archive.
  What `main` compiles for its caches has to have the same flags, or nothing hits
  (`scripts/ci-lanes.test.ts`).
- **Every cache a pull request reads is refreshed by every merge**, proven or not
  (`scripts/ci-lanes.test.ts`). clang-tidy's was not: main's stayed that of its last unproven
  push, five days old, and each pull request linted all 821 files again. A merge now lints what
  it brought. macOS's objects are the exception: only a merge that ran macOS refreshes them.
- **The archives hold one build, and no cache has a cap.** `main` trims each ccache to the objects
  its build used before it saves it. Untrimmed, three generations filled the repository's 10 GB.
  A cap (`CCACHE_MAXSIZE`) is what a growing tree passes unseen: ccache then evicts what was
  restored just before the build asks for it. Main's gcc cell did so under 600 MB: 1.2% hits in
  all 13 runs of 2026-12-24 and 25, and 17 to 23 minutes of compiling in each. With its objects
  kept it should build as Windows does, in 3 to 4: read the first two merges.
- **clang-tidy's verdicts are saved as soon as its shards are done** (`tidy-cache`), not by
  `Aggregate CI`, which waits for the whole suite. On 2026-12-25 two merges that started in
  between linted 500 files again, 60 machine minutes each.
- **What lints no C++ starts no clang-tidy.** A pull request of documents and one bench ran six jobs over
  all 1,353 files, because a path the planner did not know reached everything. `INERT` in
  `scripts/lib/tidy-scope.ts` names what reaches no source, and a test lists each tracked file that still
  reaches all.
- **clang-tidy shards are planned from what is left to lint**, balanced by `scripts/lib/tidy-costs.json`:
  at most eight, and no more than leave the run at 18 lanes (`tidyMost` in `scripts/lib/ci-plan.ts`). An all-cached run used to start six jobs of 30 s each. CI
  passes `--enforced`: only the checks that can fail the run. When the shards drift more than
  a minute or two apart, refresh the table from two or more runs that linted much (a test fails
  once it misses a fifth of the files; a file those runs do not have keeps its cost):
  `(gh run view <id> --log; gh run view <id2> --log) | bun run scripts/tidy-costs.ts`.
- **A clean clang-tidy verdict is replayed** while every input is byte-identical: the binary,
  `.clang-tidy`/`.clang-format`, the compile flags and each header the last run opened
  (`scripts/lib/tidy-cache.ts`). A header has the flags of a source beside it
  (`scripts/lib/tidy-db.ts`), so a new test no longer costs every header its verdict. A failure
  is never cached. Suspect a stale hit:
  `rm -rf build/dev/tidy-cache`.
- **The suites are sharded by test binary** (see [testing.md](testing.md)), into more jobs when
  over 40 sources are to compile again. The clang-tidy plan counts them: a verdict and an object
  are made from the same bytes (`reachOf`, `SHARDS` in `scripts/lib/ci-plan.ts`). When the
  shards' Test steps drift more than a minute apart:
  `(gh run view <id> --log; gh run view <id2> --log) | bun run scripts/suite-costs.ts`.
- **macOS and Windows on a pull request** run for code that names them, and for a change of how
  everything is built. A `CMakeLists.txt` that lists one more source or suite is no such change,
  nor is a `ci.yml` whose `portability` job stays what it was (`scripts/lib/portable-change.ts`
  reads both sides). They leave out the suites that say the same on every system, which run on
  `main`. `WINDOWS_SOURCE`, `MACOS_SOURCES` and `PLATFORM_SUITES` say which is which;
  `scripts/ci-portability.test.ts` holds each against the code.
- **A Windows break in shared code shows on the push to `main`**, not on the PR.

Measured, from the logs of five runs of 2026-12-21 and 22, before the present layout:

| Run                                          | Minutes   | Wall, min   | Longest lanes                                |
| -------------------------------------------- | --------- | ----------- | -------------------------------------------- |
| first push, most objects to compile (3 runs) | 139 – 153 | 23.2 – 24.0 | Windows 14 – 23, macOS 17 – 20, ASan 14 – 22 |
| later push, few objects to compile (1 run)   | 90        | 19.7        | Windows 18.7, macOS 16.4, ASan 7.3           |
| merge to `main`, proven, no cell of its own  | 48        | 16.0        | gcc 14.8                                     |

The present layout. The first row and the last two are measured (runs 51959579413, 52021320637 and
51961987348). The two between are **arithmetic, not measured runs**: what the jobs of run 51956279440
compiled and linted, at its seconds for each, dealt out as the plan now does. Read the next wide runs
(`bun run scripts/ci-minutes.ts`) before trusting them.

| A run for                                                | Lanes | Wall, min | Bound by                                      |
| -------------------------------------------------------- | ----- | --------- | --------------------------------------------- |
| engine PR, few objects to compile                        | 7     | 7         | the ASan tests                                |
| engine PR, most objects to compile, 750 files to lint    | 16    | ~10       | clang-tidy, 8 jobs                            |
| … with macOS and Windows beside it                       | 18    | ~13       | clang-tidy, 6 jobs                            |
| a flag or a pin that makes every object of `dev` another | 16+   | 17        | dev shard 1, which has the vendored C as well |
| the merge to `main`                                      | —     | 30        | gcc and Windows, whole                        |

What would bring the third row under ten: clang-tidy 22, which Ubuntu 26.04 has. Over 40 files it took 410 s of
CPU where 18 took 614. It finds 30 things in the checks we enforce that 18 does not, and has 41 new checks
to choose from.

The merge costs what it makes stale: every cache is compiled for, and clang-tidy runs, on
objects and files the pull request changed. The pull requests after it save that.

**A Windows cell**, one of two, in seconds. Measured: the medians and ranges of the 8 warm and 2
cold ones of 2026-12-22. Expected: arithmetic, of the changes named, on a runner of middling
speed; a slow one takes 1.5 times as long.

| Step                          | Warm, measured  | Cold, measured | Expected, warm / cold | By                                                 |
| ----------------------------- | --------------- | -------------- | --------------------- | -------------------------------------------------- |
| checkout, Bun, ccache         | 14              | 16             | same                  |                                                    |
| unpack the dependencies       | 18 (11 – 25)    | 25, 39         | 4                     | the checkout's disk, not the home directory's      |
| restore and fetch the objects | 20 (13 – 33)    | 10             | 15                    | no debug info in them                              |
| graph-lite alone (one cell)   | 36              | 39             | 20                    | ccache                                             |
| toolchain and configure       | 18 (12 – 38)    | 21, 33         | same                  |                                                    |
| compile                       | 15 – 25         | 230, 690       | 20 / 310              | a precompiled header, twice as fast; no debug info |
| link                          | 10 – 70         | 60             | 15                    | no PDB beside each of 85 binaries                  |
| test                          | 94 (70 – 123)   | 90, 121        | 80                    | 146 s of CPU that say the same everywhere left out |
| hand over the objects         | 5 (2 – 25)      | 5              | 4                     |                                                    |
| **the job, minutes**          | 4.1 (3.6 – 5.3) | 9.0, 16.1      | 3.2 / 8.2             |                                                    |

Not a factor there: Defender, which the image turns off and whose exclusions name both disks, and
a Dev Drive, since the checkout is on the runner's fast local disk already.

Of the last 55 merges that built anything, 45 had brought a macOS or Windows cell, whole;
under the present rules 32 would, and run the shorter part (replayed over the history).

## Presets

| Preset     | For                                                         | Run it with                                                                                                                                                                                                                |
| ---------- | ----------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `dev`      | the gate: debug, warnings as errors, tests                  | `bin/dev test [regex]`                                                                                                                                                                                                     |
| `dev-lite` | `dev` on a low-RAM box: `-Og -g1`, same targets             | `bin/dev build dev-lite` then `bun run scripts/ctest.ts --preset dev-lite`                                                                                                                                                 |
| `asan`     | ASan + UBSan, part of the full gate                         | `bin/dev asan`                                                                                                                                                                                                             |
| `tsan`     | ThreadSanitizer; not in the gate; `--deep` on `concurrency` | `bin/dev tsan [regex]`                                                                                                                                                                                                     |
| `fuzz`     | clang, the libFuzzer targets under ASan + UBSan             | `bin/dev fuzz <target> [secs]` (`fuzz_jsonrpc`, `fuzz_hook_pattern`, `fuzz_gitignore`, `fuzz_git_index`, `fuzz_position`, `fuzz_repo_files`, `fuzz_download`, `fuzz_extract`, `fuzz_types`, `fuzz_load`, `fuzz_roundtrip`) |
| `trace`    | clang `-ftime-trace`, one JSON per object                   | `bin/dev build-times --trace`                                                                                                                                                                                              |
| `bench`    | Release with frame pointers, `graph_lite_bench`             | `bin/dev bench`                                                                                                                                                                                                            |
| `release`  | what ships                                                  | `bin/dev build release`                                                                                                                                                                                                    |

`dev-lite` uses `-Og`, not `-O1`: at `-O1` gcc inlines the replaced `operator
delete` in the two graph-lite allocation-probe tests and `-Wmismatched-new-delete`
fires on correct code, which `-Werror` turns into a failed build.

A daemon of a build you replaced: `ulsp daemon stop`. A killed one leaves nothing to clean
([daemon.md](../engine/daemon.md)).

## Worktrees

A second branch in flight, or a workstream of a [large one](large-work.md), lives under
`.claude/worktrees/` of the main checkout:

```bash
bin/dev worktree add fix/utf16-surrogate   # the branch here, on origin, or new from main
bin/dev worktree add wip/a --from feat/b   # new, from another branch than main
bin/dev worktree list                      # each one, and whether somebody uses it
bin/dev worktree rm fix-utf16-surrogate --dry-run
```

`rm` moves the worktree to `.claude/worktrees-quarantine/` and then deletes only its build
trees, `node_modules/` and `.cache/clangd/` there, **with everything in them, notes
included**. It names each first. While a tracked file has changes it deletes nothing and only
moves. Commits, and changed, untracked and other ignored files are kept. It prints the command that deletes them for good,
`git worktree remove --force <path>`.
It refuses while the worktree is locked, a build runs in it, or a process works in it (the
last is checked on Linux only).

`bin/dev doctor` lists the stale ones: merged into `origin/main`, part of a merged pull request (as the
branches of its workstreams are), or upstream deleted.
`bin/dev doctor --fix` moves those that are clean **and** merged into
`.claude/worktrees-quarantine/`, and prints why it kept the others. A workstream is one it always keeps: the
pull request it went into may have changed or reverted its work before it landed. Look, then `bin/dev worktree rm`.
A locked worktree is in use and is never touched. Doctor lists stale local branches for manual review.

## Dependencies: fetched once, at configure

Third-party code is not in the checkout. The first configure downloads every
pinned archive (`third_party/manifest.json`, sha256-checked) into the shared CPM
cache — `$CPM_SOURCE_CACHE`, default `~/.cache/CPM` — and every later configure,
build tree and worktree reuses it. No network at build or test time after that.

| Need                                   | Command                                        |
| -------------------------------------- | ---------------------------------------------- |
| prefetch everything, print the cache   | `bin/dev deps`                                 |
| prove the cache alone is enough        | `bin/dev deps --offline-check`                 |
| configure with downloads forbidden     | `cmake --preset dev -DULSP_DEPS_OFFLINE=ON`    |
| build one dependency from a local copy | `cmake --preset dev -DCPM_<name>_SOURCE=<dir>` |

`bin/dev deps` configures its own fresh tree (`build/deps`) in both modes, so it
never inherits a build tree's remembered offline setting or cache path, and it
hides a system GoogleTest so the pinned one is fetched and checked too.

A configure error naming a dependency names its URL and the fix; an incomplete
cache entry from an interrupted download is discarded and re-fetched on the next
configure.

## How "changed" is computed

`scripts/lib/affected.ts` is a pure function of the changed-file list: no git, no
fs, no process. One implementation, three consumers — the local `--changed` tier,
`bin/dev build`, and CI's `detect` job. If local scoping and CI scoping drift,
"green locally" stops meaning anything, so they read the same function rather than
two descriptions of the same rule.

It maps files to owning subsystems, then fans out through the **one-way**
dependency graph: a `graph-lite/` change re-verifies engine, analysis, daemon and
cli; an `engine/` change never re-verifies graph-lite. A change to the build itself
(`CMakeLists.txt`, `CMakePresets.json`, `cmake/`, `third_party/`, `ci.yml`, a script
a build lane runs) widens to everything. Any other script, `bin/` or workflow change
builds nothing: the always-steps check it whole. The docs and packaging files a suite
reads or the binary embeds belong to that suite's subsystem, and `bindings/` to graph-lite: the
release lane runs their tests against it.

Locally it counts uncommitted **and untracked** files — an agent works uncommitted
by definition, and a detector that only sees commits reports "nothing changed" for
exactly the state being asked about.

## Blind spots, stated on purpose

`--changed` will not show what only the sanitizers, clang-tidy, gcc, a release build, macOS or Windows
catch. The pull request's CI has all of them but gcc's dev suite and, for code that names no system,
macOS and Windows: `main` runs those. Undocumented it would be a trap.

## Fail one, fix one

Run the tiers in order, stop at the first failure, fix, re-run **only that
command**. Chaining with `&&` and re-running the chain wastes the fast tiers on a
known-failing state. `bin/check` prints the exact re-run command for the step that
failed, and the one that goes on from there: `bin/check --from <step>`. The steps
before it ran on the tree before your fix, so such a run never counts as the gate and
says so: the whole of `bin/check` does.

A test that fails "per-test CPU budget" is reported with its CPU time and the machine's
load beside its wall time. Little CPU under a high load is the machine, not the test:
run that step again when it is quiet. The limit does not move.

Never trust a piped exit code — `cmd | tail; echo $?` reports `tail`'s status. Run
the tool directly, or check `${PIPESTATUS[0]}`.
