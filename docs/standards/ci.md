# What CI runs, and what it costs

For whoever changes a workflow, the planner or a shard, or asks why a run took as long as it did. What to
run yourself, and when: [dev-loop.md](dev-loop.md).

`detect` decides once, from the commit's content (`scripts/lib/ci-plan.ts`, tested against
each kind of change), and every other job follows its outputs. Minutes are billed per job,
rounded up; nothing runs on a schedule.

| The run is for                             | It runs                                                                                       |
| ------------------------------------------ | --------------------------------------------------------------------------------------------- |
| a docs-only change                         | detect, the guards, the script tests, the aggregate                                           |
| a pull request that builds                 | + clang dev suite in 2 jobs, 4 ASan shards, the release build, clang-tidy as needed           |
| … with most of the engine to compile again | the same in more jobs: one for objects, and 2 for macOS if it runs at all                     |
| … naming a Windows-only source             | + the suites that may differ there, on Windows, in 2 jobs                                     |
| … naming code macOS runs differently       | + the same on macOS                                                                           |
| … touching graph-lite                      | + Windows, and graph-lite standalone on both                                                  |
| … changing how everything is built         | + both, and graph-lite standalone on both                                                     |
| … changing how a release is built          | + `release-build.yml`, once per recipe: its five targets, ~70 machine minutes                 |
| its merge to `main`, same tree             | gcc dev suite and all of Windows, 2 jobs each, all of macOS if the PR ran it, and every cache |
| any other push to `main`                   | everything, both compilers, clang-tidy on every source                                        |
| a release PR, and its merge                | detect, the guards, the script tests, the aggregate                                           |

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
  the gcc and Windows suites on them, and a release builds what it ships from nothing.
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
  What `main` compiles for its caches has to have the same flags, or nothing hits, and so has every
  other workflow that starts from them (`scripts/ci-lanes.test.ts`): the Rust ground truth had others, and
  the release of 1.4.0 waited 17 minutes while it compiled what the cache held.
- **Every cache a pull request reads is refreshed by every merge**, proven or not
  (`scripts/ci-lanes.test.ts`). clang-tidy's was not: main's stayed that of its last unproven
  push, five days old, and each pull request linted all 821 files again. A merge now lints what
  it brought. macOS's objects are the exception: only a merge that ran macOS refreshes them.
- **The archives hold one build, and no cache has a cap.** `main` trims each ccache to the objects
  its build used before it saves it. Untrimmed, three generations filled the repository's 10 GB.
  A cap (`CCACHE_MAXSIZE`) is what a growing tree passes unseen: ccache then evicts what was
  restored just before the build asks for it. Main's gcc cell did so under 600 MB: 1.2% hits in
  all 13 runs of 2026-12-24 and 25, and 17 to 23 minutes of compiling in each. With its objects
  kept it builds in half a minute (99.95% hits, runs 52075812266 and 52090963754).
- **The 10 GB evict nothing that is wanted.** GitHub drops what was used longest ago, and an archive is
  superseded by the next merge: in 16 runs of 2026-12-27 and 28 each of 40 compile jobs found its newest one.
  With debug info in them two merges were all there was room for; without, one merge writes about 2 GB:
  gcc 0.35, clang 0.28, ASan 0.39, release 0.04, macOS 0.33 (it was 1.1), Windows 0.38, and up to half as
  much again for the two that are split. The packages, the dependencies and Bun are 0.7 GB together, once.
  A release and its rehearsal save nothing (`scripts/release-parity.test.ts`): each left two of Bun, 144 MB.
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
- **A clang-tidy shard is as long as its runner is slow.** On run 52199316824 the eight were planned at
  2,325 to 2,362 s each and took 1,815 to 3,443: every file of one took 0.74 of its cost, every file of
  another 1.4. New costs change nothing about that.
- **`main`'s two longest suites are split too**, gcc's and Windows's: a release waits for that verdict.
  No job of a split suite compiles every object, so each saves an archive of its own, and whoever starts
  from them restores both (`Archives` in `scripts/lib/ci-plan.ts`). What both halves need, some 1,000 of
  1,800 objects, is in both, and is compiled twice when it changed.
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

The present layout. The fourth row is measured (run 52021320637). The others are **arithmetic, not
measured runs**: what the jobs of runs 51956279440, 52199316824 and seven narrow ones of 2026-12-27
compiled, linted and tested, at their seconds for each, dealt out as the plan now does. Read the next runs
(`bun run scripts/ci-minutes.ts`) before trusting them.

| A run for                                                | Lanes | Wall, min | Bound by                                      |
| -------------------------------------------------------- | ----- | --------- | --------------------------------------------- |
| engine PR, few objects to compile                        | 8     | 6         | the ASan tests (the dev suite whole: 7 to 11) |
| engine PR, most objects to compile, 750 files to lint    | 16    | ~10       | clang-tidy, 8 jobs                            |
| … with macOS and Windows beside it                       | 18    | ~13       | clang-tidy, 6 jobs                            |
| a flag or a pin that makes every object of `dev` another | 16+   | 17        | dev shard 1, which has the vendored C as well |
| the merge to `main`, few objects to compile              | —     | ~8        | Windows (whole: 10 – 15, measured)            |
| … most of them                                           | —     | ~20       | Windows (whole: 23 – 31, measured)            |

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
