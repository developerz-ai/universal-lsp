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
| A pull request's CI                       | p50 ≤ 6 min, p95 ≤ 11 min  | [what CI runs](ci.md)                                                                              |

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
when most files of the target include it: an edit to it rebuilds the target. The `release` preset,
the published macOS binaries and clang-tidy compile without any of it, so a file still has to include
what it uses. On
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
