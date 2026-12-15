# The dev loop — which check to run when

Two different questions wear the word "check", and answering the inner-loop one
with the outer-loop command is the largest avoidable waste of wall clock here —
an agent pays it on **every edit**.

| Question                                          | Command                     | Cost   |
| ------------------------------------------------- | --------------------------- | ------ |
| did my last edit format + pass the guards?        | `bin/check --files <paths>` | < 3s   |
| do the subsystems I touched still build and pass? | `bin/check --changed`       | < 30s  |
| is the repo green?                                | `bin/check`                 | ~1 min |

`bin/check` configures five build trees (dev, graph-lite standalone, dev-lite, release,
asan) and runs the suite twice, once under ASan and UBSan. Run it **once**, before pushing — in the background if that is slow.

Every `bin/check` run writes its full output to its own file,
`tmp/check/<start>-<pid>.log` in this checkout, and prints the path. Read that,
not a redirect into a shared directory: several agents redirecting into one
fixed-name file read each other's verdicts.

`bin/check --files` with nothing but the paths is the fast tier because every step
is narrowed to them; only the repo guards read the whole tree.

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

**Workers follow memory, not cores.** Both commands size ninja, ctest and the link
pool from the memory this process may use: the tightest cgroup cap, else the
machine's RAM less 1 GiB (`scripts/lib/mem-budget.ts`). `bin/check` prints the plan
first. It does not know about other builds on the machine. For four worktrees on
32 GB, give each its share, or set one level by hand; what you set always wins:

```bash
ULSP_MEMORY_BUDGET_MIB=8192 bin/check
CMAKE_BUILD_PARALLEL_LEVEL=4 CTEST_PARALLEL_LEVEL=4 bin/dev test
```

Each worktree keeps its own build tree and logs while reusing the compiler cache.
Ctrl-C or a `timeout` ends everything the command started.

## First 5 minutes

```bash
bin/setup                              # prerequisites, then configures build/dev
bin/dev doctor                         # every row green, or the row says what to run
bin/dev build                          # first build compiles; later ones are ccache hits
bin/dev test graph_lite_store_test     # builds and runs one suite, by ctest regex
bin/check --changed                    # the tier to run after each slice
```

clangd needs nothing else: the committed `.clangd` reads the compile database
`bin/setup` just wrote. No toolchain on the host? Open the repo in its devcontainer
(`.devcontainer/`): it builds `docker/ci.Dockerfile`, the image CI runs in. `bin/dev help` lists every other command, `bin/dev <command> --help` explains one.

## Before you push

```bash
bin/dev tidy --changed     # clang-tidy on the sources your change reaches, as CI runs it
heavy bin/check            # the full gate, one at a time on this machine
```

clang-tidy is not part of `bin/check`; CI runs it on every pull request. The pinned
clang-tidy 18 cannot read the C++ library of a much newer GCC, so the driver tries the
installed ones and takes the newest that parses (it prints which). When none does it stops
and names the package to install.

A source costs about 17 s of CPU the first time (measured: 11 files in 95 s with 4 workers
on a busy 16-core machine) and nothing after, until one of its inputs changes: the same
11 files took 8 s again, most of it finding the GCC. A change to a widely included header,
the build or `ci.yml` reaches hundreds of sources: leave those to CI's shards.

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

| Loop                                      | Budget                     | What keeps it there                                                                |
| ----------------------------------------- | -------------------------- | ---------------------------------------------------------------------------------- |
| Edit one `.cpp` → rebuild + run its suite | ≤ 5 s                      | ccache; low RAM: `bin/dev build dev-lite`, `ctest --preset dev-lite -R <regex>`    |
| `bin/check --files`                       | ≤ 3 s                      | format + guards on those files, no build                                           |
| `bin/check --changed`                     | ≤ 30 s                     | scoped build + tests of the affected subsystems                                    |
| Full `bin/check`                          | ≤ 3 min local, ≤ 5 min CI  | TSan and fuzzing stay out of it (`bin/dev tsan`, the `fuzz` preset)                |
| Cold `bin/setup` → green build            | ≤ 10 min on 4 cores / 8 GB | `dev-lite` on a box under 16 GB RAM, picked by hand                                |
| A pull request's CI                       | p50 ≤ 3 min, p95 ≤ 5 min   | every lane ≤ 2.5 min warm: see [What makes CI fast here](#what-makes-ci-fast-here) |

`bin/dev doctor --timings` runs the first three loops and judges each against
the number in this table (it reads the table, so edit budgets here). The rest are
timed where they run: `time heavy bin/check`, the CI run page, and the daily
`CI minutes` job summary. A miss is a defect.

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
  root (`./tests/graph-lite/store_test.cpp`). **Run gdb from the repo root.**
- A compile definition holding an absolute path (`-DFIXTURE_DIR="/home/…"`) makes
  that one translation unit miss in every other checkout. Three do today.

The test suites share one precompiled `gtest.h`. Clang omits header timestamps
from that artifact so a cache hit remains usable across worktrees. Ninja still
tracks the header dependencies. Links run at most one per 4 GB of RAM so a small
box does not swap.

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

## What makes CI fast here

A pull request's required check is `detect` (~15 s), then every lane at once,
then the aggregate: 3 minutes means no lane over ~2.5. Measured on warm PR run
49279038442 (6.9 min, a two-file change) and what each lane is expected to take
since the 2026-12-14 rework. **The "after" column is arithmetic over that run's
step times, not yet a measured run**: read the next 20 PR runs before trusting it.

| Lane                  | Before (measured)               | After (expected) | What changed                                                     |
| --------------------- | ------------------------------- | ---------------- | ---------------------------------------------------------------- |
| Detect                | 16 s                            | 16 s             | —                                                                |
| Format + guards       | 41 s                            | ~45 s            | —                                                                |
| Build + test (clang)  | 191 s: build 37, tests 127      | ~140 s           | 2 shards of `ctest -I`                                           |
| ASan + UBSan          | 368 s x 2: links 102, tests 239 | ~150-160 s x 6   | a shard owns whole test binaries and links only those            |
| Release build smoke   | 62 s                            | 62 s             | —                                                                |
| clang-tidy            | 77 s (1 shard)                  | 77 s             | —                                                                |
| Portability (Windows) | 382 s: build ~110, tests ~200   | not on this PR   | on a PR only for Windows or graph-lite code; every build on main |
| **Run, wall clock**   | **6.9 min**                     | **~3.0-3.2 min** |                                                                  |

A change that misses the ccache (a widely included header, a build-config file)
still compiles everything in every lane: run 49229595205 took 16.3 min, with
348 s of dev build, 401 s of ASan build per shard and six tidy shards of 7-11
min. Nothing here shortens that compile; the p95 target is not met by this work.

Each of these has a guard in `scripts/`.

- **ccache sized above one full build.** Every build job restores the newest
  `main` archive (only a push to `main` saves). A cap below one build evicts
  restored objects before the build reaches them: at 300M every job sat at
  100-113% full and ASan hit 2-16%. `scripts/ci-shards.test.ts` holds each job's
  `CCACHE_MAXSIZE` above its measured build, and the statistics step warns on any
  eviction.
- **The ASan suite is sharded by test binary**, six jobs (see
  [testing.md](testing.md)). With a warm ccache an ASan build is link time, 240
  sanitized executables in ~100 s; a `ctest -I` shard linked all of them to run
  a slice. `scripts/lib/asan-shards.ts` gives each shard whole binaries,
  balanced by `scripts/lib/asan-costs.json`; shard 1 builds the whole tree and
  runs whatever no other shard owns. When the shards' Test steps drift more
  than a minute apart: `gh run view <id> --log | bun run scripts/asan-costs.ts`.
  The costliest suite, `analysis_resolve_test`, is a sixth of the suite's test
  time by itself: a seventh shard would not shorten the longest one. Splitting
  that suite would.
- **The dev suite is two shards** of `ctest --preset dev -I I,,2`, each
  building the whole tree (unsanitized links are 37 s).
- **The Windows cell is not on every PR.** It is 6-12 minutes (run
  49229595205: 758 s). `detect` plans it on a pull request only when the diff
  names a Windows source (`WINDOWS_SOURCE` in `scripts/lib/affected.ts`, held
  against every `if(WIN32)` source by `scripts/ci-portability.test.ts`) or
  reaches graph-lite; main, the merge queue and a manual run build and test
  Windows for every build. The cost: a Windows break in shared code (an
  `#ifdef _WIN32` inside a common file) now shows on the push to `main`, not on
  the PR. A release waits for that run, so it cannot ship.
- **A job budget.** The org's free plan runs 20 jobs at once across every PR
  and release. An ordinary PR run is 13-14 jobs (11-12 at its peak), each under
  3 minutes; the widest (every tidy shard, both portability cells) is 20, 18 at
  its peak, where it was 15 and 13. `scripts/ci-shards.test.ts` holds both. A
  shard added shortens one PR and queues every other.
- **clang-tidy shards are balanced by cost**, not file count: `detect` plans up
  to six from `scripts/lib/tidy-costs.json`. When the shards' clang-tidy steps
  drift more than a minute or two apart, refresh the table from two or more full
  runs (each file costs its mean):
  `(gh run view <id> --log; gh run view <id2> --log) | bun run scripts/tidy-costs.ts`.
- **clang-tidy replays unchanged files.** A file whose every input — the
  binary, `.clang-tidy`/`.clang-format`, its compile flags, and each header its
  last clean run opened (clang's `-H` trace) — is byte-identical is not linted
  again: its clean output is replayed from `build/dev/tidy-cache`
  (`scripts/lib/tidy-cache.ts`). Locally that is every `bin/dev tidy` after the
  first; in CI each shard restores `main`'s cache, and only a clean full run on
  `main` saves it (the aggregate job merges the shards' entries). A failure is
  never cached, nor a run with extra clang-tidy arguments, and a new header
  sharing a name with one a file opened re-lints that file. Suspect a stale
  hit: `rm -rf build/dev/tidy-cache`.

## Presets

| Preset     | For                                                        | Run it with                                                                                                                                                          |
| ---------- | ---------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `dev`      | the gate: debug, warnings as errors, tests                 | `bin/dev test [regex]`                                                                                                                                               |
| `dev-lite` | `dev` on a low-RAM box: `-Og -g1`, same targets            | `bin/dev build dev-lite` then `ctest --preset dev-lite`                                                                                                              |
| `asan`     | ASan + UBSan, part of the full gate                        | `bin/dev asan`                                                                                                                                                       |
| `tsan`     | ThreadSanitizer; not in the gate, nightly on `concurrency` | `bin/dev tsan [regex]`                                                                                                                                               |
| `fuzz`     | clang, the libFuzzer targets under ASan + UBSan            | `bin/dev fuzz <target> [secs]` (`fuzz_jsonrpc`, `fuzz_hook_pattern`, `fuzz_gitignore`, `fuzz_position`, `fuzz_extract`, `fuzz_types`, `fuzz_load`, `fuzz_roundtrip`) |
| `trace`    | clang `-ftime-trace`, one JSON per object                  | `bin/dev build-times --trace`                                                                                                                                        |
| `bench`    | Release with frame pointers, `graph_lite_bench`            | `bin/dev bench`                                                                                                                                                      |
| `release`  | what ships                                                 | `bin/dev build release`                                                                                                                                              |

`dev-lite` uses `-Og`, not `-O1`: at `-O1` gcc inlines the replaced `operator
delete` in the two graph-lite allocation-probe tests and `-Wmismatched-new-delete`
fires on correct code, which `-Werror` turns into a failed build.

`bin/stop` removes daemon sockets left under `$XDG_RUNTIME_DIR/ulsp/`.

## Worktrees

A second branch in flight lives under `.claude/worktrees/` of the main checkout:

```bash
bin/dev worktree add fix/utf16-surrogate   # the branch here, on origin, or new from main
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

`bin/dev doctor` lists the stale ones (merged into `origin/main`, or upstream deleted).
`bin/dev doctor --fix` moves those that are clean **and** merged into
`.claude/worktrees-quarantine/`, and prints why it kept the others. A locked worktree is in
use and is never touched. Doctor lists stale local branches for manual review.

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
reads or the binary embeds belong to that suite's subsystem.

Locally it counts uncommitted **and untracked** files — an agent works uncommitted
by definition, and a detector that only sees commits reports "nothing changed" for
exactly the state being asked about.

## Blind spots, stated on purpose

`--changed` is scoped. It will not show:

- a break in a subsystem the diff did not touch or fan out to;
- anything only the sanitizer build catches;
- anything only an integration test covers.

That is an acceptable trade **because** the full gate runs before push. Undocumented
it would be a trap.

## Fail one, fix one

Run the tiers in order, stop at the first failure, fix, re-run **only that
command**. Chaining with `&&` and re-running the chain wastes the fast tiers on a
known-failing state. `bin/check` prints the exact re-run command for the step that
failed, and the one that goes on from there: `bin/check --from <step>`. The steps
before it ran on the tree before your fix, so such a run never counts as the gate and
says so; run the whole of `bin/check` before you push.

A test that fails "per-test time budget" is reported with its CPU time and the machine's
load beside its wall time. Little CPU under a high load is the machine, not the test:
run that step again when it is quiet. The limit does not move.

Never trust a piped exit code — `cmd | tail; echo $?` reports `tail`'s status. Run
the tool directly, or check `${PIPESTATUS[0]}`.
