# The dev loop — which check to run when

Two different questions wear the word "check", and answering the inner-loop one
with the outer-loop command is the largest avoidable waste of wall clock here —
an agent pays it on **every edit**.

| Question                                          | Command                     | Cost   |
| ------------------------------------------------- | --------------------------- | ------ |
| did my last edit format + pass the guards?        | `bin/check --files <paths>` | < 3s   |
| do the subsystems I touched still build and pass? | `bin/check --changed`       | < 30s  |
| is the repo green?                                | `bin/check`                 | ~1 min |

`bin/check` configures four build trees (dev, graph-lite standalone, release,
asan) and runs the suite twice, once under ASan and UBSan. Run it **once**, before pushing — in the background if that is slow.

Every `bin/check` run writes its full output to its own file,
`tmp/check/<start>-<pid>.log` in this checkout, and prints the path. Read that,
not a redirect into a shared directory: several agents redirecting into one
fixed-name file read each other's verdicts.

When several agents build on one machine, divide the allocated cores among the
active worktrees. For four worktrees sharing 16 cores, each can run its gate
with the standard CMake and CTest limits:

```bash
CMAKE_BUILD_PARALLEL_LEVEL=4 CTEST_PARALLEL_LEVEL=4 bin/check
```

Use the same limits with `bin/dev build` or `bin/dev test`. Each worktree keeps
its own build tree and logs while reusing the compiler cache.

## First 5 minutes

```bash
bin/setup                              # prerequisites, then configures build/dev
bin/dev doctor                         # every row green, or the row says what to run
bin/dev build                          # first build compiles; later ones are ccache hits
bin/dev test graph_lite_store_test     # one suite, by ctest regex
bin/check --changed                    # the tier to run after each slice
```

clangd needs nothing else: the committed `.clangd` reads the compile database
`bin/setup` just wrote. No toolchain on the host? Open the repo in its devcontainer
(`.devcontainer/`): it builds `docker/ci.Dockerfile`, the image CI runs in. `bun run scripts/help.ts` lists every other command.

## Speed budgets

Budgets, not rituals: every check has to earn its seconds, and a loop that runs
over its budget is a bug to fix, not a cost to absorb.

| Loop                                      | Budget                     | What keeps it there                                                             |
| ----------------------------------------- | -------------------------- | ------------------------------------------------------------------------------- |
| Edit one `.cpp` → rebuild + run its suite | ≤ 5 s                      | ccache; low RAM: `bin/dev build dev-lite`, `ctest --preset dev-lite -R <regex>` |
| `bin/check --files`                       | ≤ 3 s                      | format + guards on those files, no build                                        |
| `bin/check --changed`                     | ≤ 30 s                     | scoped build + tests of the affected subsystems                                 |
| Full `bin/check`                          | ≤ 3 min local, ≤ 5 min CI  | TSan and fuzzing stay out of it (`bin/dev tsan`, the `fuzz` preset)             |
| Cold `bin/setup` → green build            | ≤ 10 min on 4 cores / 8 GB | `dev-lite` on a box under 16 GB RAM, picked by hand                             |
| A pull request's CI                       | p50 ≤ 3 min, p95 ≤ 5 min   | one compiler cell (clang), ccache restored from `main`, gcc cell on main        |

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
```

## What makes CI fast here

The PR critical path is the ASan + UBSan lane. Three things keep it short; each
has a guard in `scripts/`.

- **ccache sized above one full build.** Every build job restores the newest
  `main` archive (only a push to `main` saves). A cap below one build evicts
  restored objects before the build reaches them: at 300M every job sat at
  100-113% full and ASan hit 2-16%. `scripts/ci-shards.test.ts` holds each job's
  `CCACHE_MAXSIZE` above its measured build, and the statistics step warns on any
  eviction.
- **The ASan suite is sharded**, two jobs of `ctest -I I,,2` (see
  [testing.md](testing.md)).
- **A job budget.** The org's free plan runs 20 jobs at once across every PR
  and release: a PR run is held to ~13 jobs, 11 at its peak. A shard added
  shortens one PR and queues every other.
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

| Preset     | For                                                        | Run it with                                                                                                                       |
| ---------- | ---------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------- |
| `dev`      | the gate: debug, warnings as errors, tests                 | `bin/dev test [regex]`                                                                                                            |
| `dev-lite` | `dev` on a low-RAM box: `-Og -g1`, same targets            | `bin/dev build dev-lite` then `ctest --preset dev-lite`                                                                           |
| `asan`     | ASan + UBSan, part of the full gate                        | `bin/dev asan`                                                                                                                    |
| `tsan`     | ThreadSanitizer; not in the gate, nightly on `concurrency` | `bin/dev tsan [regex]`                                                                                                            |
| `fuzz`     | clang, the libFuzzer targets under ASan + UBSan            | `bin/dev fuzz <target> [secs]` (`fuzz_jsonrpc`, `fuzz_hook_pattern`, `fuzz_extract`, `fuzz_types`, `fuzz_load`, `fuzz_roundtrip`) |
| `trace`    | clang `-ftime-trace`, one JSON per object                  | `bin/dev build-times --trace`                                                                                                     |
| `bench`    | Release with frame pointers, `graph_lite_bench`            | `bin/dev bench`                                                                                                                   |
| `release`  | what ships                                                 | `bin/dev build release`                                                                                                           |

`dev-lite` uses `-Og`, not `-O1`: at `-O1` gcc inlines the replaced `operator
delete` in the two graph-lite allocation-probe tests and `-Wmismatched-new-delete`
fires on correct code, which `-Werror` turns into a failed build.

`bin/stop` removes daemon sockets left under `$XDG_RUNTIME_DIR/ulsp/`.

## Worktrees

A second branch in flight lives under `.claude/worktrees/`, and outlives its PR
unless someone removes it — with its build tree. `bin/dev doctor` lists the stale
ones (branch merged into `origin/main`, or its upstream deleted); `bin/dev doctor
--fix` moves those that are clean **and** merged into
`.claude/worktrees-quarantine/` and prints why it kept each of the others. Moved,
not deleted: `git worktree remove` deletes ignored files without asking, and an
ignored `.env` or note may be the only copy. Each stays a worktree at its new
path; `git worktree remove` it once nothing in it is needed — that is what frees
the disk. A locked worktree is in use and is never touched. Doctor lists stale
local branches for manual review. Quarantining requires Git 2.36 or later so
Git can report each worktree path literally.

### Disk hygiene

Run `bin/dev doctor --disk` with Git 2.36 or later for free space on the checkout volume,
generated directory sizes across registered worktrees, and the shared compiler,
dependency and QA corpus caches. The report includes quarantined worktrees
while Git still registers them and identifies Git's worktree locks.

After a PR lands, confirm its checkout is idle before running
`bin/dev clean --all` in that worktree. The command clears its `build/` tree.
Git history, ignored notes, the shared caches and the gate logs stay available.
Use `bin/dev clean <preset>` to keep the other preset builds warm.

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
cli; an `engine/` change never re-verifies graph-lite. A root or build-config
change (`CMakeLists.txt`, `cmake/`, `scripts/`, `bin/`, workflows) widens to
everything.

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
failed.

Never trust a piped exit code — `cmd | tail; echo $?` reports `tail`'s status. Run
the tool directly, or check `${PIPESTATUS[0]}`.
