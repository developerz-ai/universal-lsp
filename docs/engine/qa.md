# Dev QA: `bin/qa`

Unit tests prove a function; `bin/qa` proves the binary on real code. It indexes
pinned real repositories, drives the CLI and an MCP session the way an agent does,
compares answers with codegraph, soaks a server, and checks the suite runs with no
toolchain. Design: [plan 101 slice 22](../plans/2026/12/07/101-finish-engine-replace-codegraph/22-qa-strategy.md).
Where each layer runs: [testing.md §QA](../standards/testing.md#qa-what-runs-where).

**Never in the gate.** It needs the network, docker, codegraph or a model CLI, and
its timings are machine-noisy. `deep.yml`, [the run before a release](releasing.md#the-deep-checks), is the
subset that needs none of those extras but the network.

**Never writes to a target repository.** Every command copies the repo's tracked
files (`git ls-files -co --exclude-standard`, or a walk that skips dependency dirs)
into a scratch dir under `$TMPDIR`, points `XDG_CACHE_HOME` there, and deletes it
when done. Local sibling checkouts are read, never written.

## Commands

| Command                                   | Does                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| ----------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `bin/qa corpus [list\|fetch [--pin]]`     | The corpus in [`tests/corpus/manifest.json`](../../tests/corpus/manifest.json): GitHub tarballs pinned by commit + sha256, fetched into `~/.cache/ulsp-corpus` (`ULSP_CORPUS_DIR`).                                                                                                                                                                                                                                                                                                                                               |
| `bin/qa smoke [repo...]`                  | `init` (time, peak RSS), `status`, no-op `sync`, one-file edit then `sync`, a query mix on the top-PageRank symbols; checks against [performance.md](performance.md).                                                                                                                                                                                                                                                                                                                                                             |
| `bin/qa big [project...] [--against bin]` | 22 large public projects at one commit each: a cold index, an agent's questions, places held to the code, an older binary beside it and what only that one finds. [real-projects.md](real-projects.md).                                                                                                                                                                                                                                                                                                                           |
| `bin/qa typing [dir] [--changes N]`       | What an editor sends: every plugin's samples, or files of a directory, cut off or with a word missing. All are indexed, then the language server is asked all it offers about each. Any that ends the process is kept in `tmp/qa/<date>/typing/`, exit 1. It found two crashes of 1.5.1 in seconds.                                                                                                                                                                                                                               |
| `bin/qa edited [project...]`              | Whether a comment at the end of an open file changes an answer of the language server about what stands above it: places drawn by a seed in the projects of `bin/qa big` or a directory, each asked what an editor asks. Exits 1 where one does, and where no answer had anything in it. [Below](#after-an-edit-binqa-edited).                                                                                                                                                                                                    |
| `bin/qa python-names [N] [--seed S]`      | What a name of a Python module means, held to Python: N small projects drawn by a seed (stars, cycles, `__all__`, a file named like a function, values, stand-ins for a module), run by `python3` whichever module is imported first, then indexed. A certain edge that some run did not take exits 1, and so does no edge where a run took one. [The rule](../analysis/README.md).                                                                                                                                               |
| `bin/qa pull [project\|directory...]`     | Ten public projects at the two ends of a real pull ([`pulls.json`](../../tests/corpus/pulls.json)), or `--commits N` of a checkout's own history: index, two edits, the pull, the way back, then all of it under a daemon; every edge as a fresh index has it. [Below](#a-pull).                                                                                                                                                                                                                                                  |
| `bin/qa mcp [repo]`                       | A scripted stdio session against `ulsp serve --mcp --no-daemon`: lifecycle errors, every tool with representative and bad arguments, cancellation, missing-index `isError`, EOF exit.                                                                                                                                                                                                                                                                                                                                             |
| `bin/qa diff-codegraph [repo]`            | Same questions to ulsp and codegraph (callers, callees, impact, search) for N sampled symbols; Jaccard over reached symbols and files, ours-only / theirs-only lists, timings.                                                                                                                                                                                                                                                                                                                                                    |
| `bin/qa callers <dir> --as <language>`    | Who calls a function, asked of ulsp and codegraph and judged by neither: 2 × N functions drawn by a seed from the SCIP index of the project (`typescript`, `python`). Calling files found, files named wrongly, whole answers right. A measurement, no gate. [Below](#who-calls-it-binqa-callers).                                                                                                                                                                                                                                |
| `bin/qa renames <dir> --as <language>`    | What a rename would write, judged by the same index: N symbols drawn by a seed, each previewed. Those it can apply, wrong lines, lines it says nothing of, lines that are open without need. `--against <ulsp>` asks an older build the same. Exits 1 on a wrong line. [Below](#what-a-rename-writes-binqa-renames).                                                                                                                                                                                                              |
| `bin/qa sweep [project...] --against v`   | The same renames by the last release and by this build, applied to copies of the projects of `bin/qa big`, and each line that only one of them wrote. Exits 1 on an answer that does not come or is not what stands on the disk, and where nothing was compared. [Below](#the-sweep-binqa-sweep).                                                                                                                                                                                                                                 |
| `bin/qa recall <repo...> [--names N]`     | Of the files that call a function, how many ulsp names and proves: the 50 functions and 50 methods called from the most files, against a text search outside comments and strings. A measurement, no gate. [Below](#files-that-call-a-function).                                                                                                                                                                                                                                                                                  |
| `bin/qa soak [minutes]`                   | One runner-mode MCP process, concurrent clients, a seeded edit storm plus `sync`; memory every 5 s. Flat heap floor (below), zero protocol errors, p99 ≤ 300 ms.                                                                                                                                                                                                                                                                                                                                                                  |
| `bin/qa load [minutes]`                   | One shared daemon, generated repositories (100 to 4000 files) opened cold together, agents that write files and ask for every one of them in the next calls, a session killed mid-request every 5 s. p50/p99 per repository, daemon memory over time; fails on a stale answer, a lost call, a repository never served, a run without a kill, or a daemon that died or is gone at the end.                                                                                                                                         |
| `bin/qa daemon-soak <repo...>`            | Real repositories on one daemon of the run's own for an hour (`--minutes`, default 60): branch switches, two SIGKILLs mid-session, an upgrade with sessions live (`--upgrade-from <old binary>`), idle offload and reload, an exhausted watch limit (`--watch-limit N`). [Below](#the-daemon-soak).                                                                                                                                                                                                                               |
| `bin/qa sandbox`                          | Every CTest test plus a `ulsp init` in a container with no compiler, git or network ([`tests/qa/sandbox/Dockerfile`](../../tests/qa/sandbox/Dockerfile)). Needs a full `bin/dev build`.                                                                                                                                                                                                                                                                                                                                           |
| `bin/qa evals [--dry-run]`                | [`evals/`](../../evals) suites run through `claude -p` per arm (grep-baseline, codegraph, ulsp); tokens, tool calls, MCP adoption, wall time, answers.                                                                                                                                                                                                                                                                                                                                                                            |
| `bin/qa tasks [set...] --model m`         | Tasks a program can check ([`evals/tasks/`](../../evals/tasks)), without ulsp, with it, and with it and its instructions: right or wrong, what was missed, calls, tokens, cost. [evals.md](evals.md#real-tasks-with-and-without-ulsp).                                                                                                                                                                                                                                                                                            |
| `bin/qa truth [set...] [--write]`         | Computes or verifies the truths of those tasks with the repository's own tests, in a scratch copy: which test files fail when a method raises, who calls it while they run. Installs the test dependencies there.                                                                                                                                                                                                                                                                                                                 |
| `bin/qa affected [set...] [--methods N]`  | Holds the tests that `affected`, `affected --sure` and `impact` list for a changed function to the test files that run it: recall, precision, length, and how many functions had a test missing. The truth is [`evals/ran/`](../../evals/ran), recorded once from a run of the project's own tests (rack, hono, django). `--list` names each test that `affected` missed. `--record` records a set anew: it runs the project's code and installs its packages, so on a disposable machine only.                                   |
| `bin/qa judge [evals.json]`               | Scores each recorded answer against its rubric with a blind `claude -p`: rubric and grading rules in the system prompt, question and answer as JSON-encoded data (never the arm); `--tools ""` and no MCP server. A failed run scores 0; an arm missing cases is incomplete and gets no parity claim. Every row is checked against the recorded corpus revision and rubric before the first judge call. The JSON includes scores and per-arm coverage. Into `tmp/qa/<date>/judged.json` of this checkout, never beside the input. |
| `bin/qa scip <repo> [--refs N]`           | Definition and reference accuracy against a SCIP index from the indexer pinned on the manifest row; gated on [`baseline.json`](../../tests/corpus/scip/baseline.json).                                                                                                                                                                                                                                                                                                                                                            |
| `bin/qa all [repo...]`                    | Smoke on each repo (default: this repo, `../developerz.ai`, ripgrep), MCP on the first, the differential on the last. Writes `tmp/qa/<date>/all.md` — paste it into the PR.                                                                                                                                                                                                                                                                                                                                                       |

Judge reports distinguish coverage of the selected run from coverage of every case
and arm in each represented suite. A sample can be complete for the selected run
while the full suite is still incomplete.

A `repo` is a manifest name or a directory. Results land in `tmp/qa/<date>/` as JSON
(gitignored). `ULSP_BIN` picks the binary (default `build/dev/ulsp`; use a release
build for numbers you publish). Exit code 1 means a check failed; 2 is a usage or
setup error.

## Verdicts

Every check is `pass`, `fail` or `gap`. A **gap** is a number the engine does not
report: the check cannot run, and that is itself a finding, never a pass.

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
`deep` row needs a baseline at its current pin (`scripts/qa/smoke.test.ts`), so a pin
bump re-measures; other targets keep the absolute budgets.

## A pull

`bin/qa pull` is the second day of an index: `smoke` changes one file, and what a suite makes up has
no file that nobody thought of. In 1.4.0 a README with a fence of Go, or a Ruby test with
`Class.new do`, made every save of a repository resolve all of it again. The answers were right and
nothing failed, so nobody was told.

Each project is indexed at the older commit. Two of the files the newer one changed come alone,
with a `sync` after each, then the rest, then the older commit is back. The same edits and the same
pull come once more under one daemon, the first asked for at once and the others left alone for
longer than the debouncer waits. At last every file gets a blank line on top, and loses it again: a
`sync` reads each of them back from what was saved, and a pull reads only those it comes by. After the
edits, the pull, the way back, the daemon, the blank lines and without them again, the graph is held to
a fresh index of the files as they are then: what one of these leaves wrong, the next may put right. The
run fails on:

- **a saved index that was not gone on from**: `resolved_anew` in an answer, or the line of the
  daemon's log that says so ([cli-json.md](cli-json.md)). A user is not told, for no answer lacks
  anything; here it is a defect of any command whose answers `bin/qa` reads;
- **an edge or a symbol that differs** from a fresh index of the same files, by the lines it joins
  and all it says of itself. `tmp/qa/<date>/pull/<project>-*.txt` lists each;
- **a `sync` with nothing to do that finds something**: what the one before it, or the daemon, missed;
- **a run that proved nothing**: no edge to compare, no indexed file that the pull changed, no log of the
  daemon.

What it costs is a report, not a verdict: the CPU of an edit and of the pull, with its share of the
first index of the same run, which is what to compare where two machines are not alike. A pull's is
to be read beside the share of the **bytes** that changed. By files it reads far worse than it is:
what a pull changes are the large files, on django 3% of the source files and 19% of their bytes.
`resolved` is how many files the pull looked up again (`ulsp sync --json`), `had to` how many have other
edges than after the two edits before it: what separates the two is work for nothing. `deep.yml`
runs four of the ten.

## The daemon soak

`bin/qa daemon-soak <repo...>` is the long day of one daemon. Each target is cloned
(`git clone --local --no-hardlinks`) into the scratch directory; the clones are what agents
write to and `git checkout` switches, and `repos.ts` refuses a write outside the scratch
directory or through a symlink in any path component. The daemon is the run's own: its binary sits at an install path of its own, its
socket and cache in the scratch directory, and it is killed only after `/proc/<pid>/exe`
says it runs that binary. Repositories are reported as `<language>-<size>`, never by name.

| Scenario      | How                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | Fails when                                                                                                                                                                       |
| ------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Agents        | One per repository (`--agents`): writes definitions in the repository's language under `__soak__/`, asks for each in the next call, asks `search`/`explore` about definitions sampled from its sources. An answer that names a wait (still loading, or `status: partial` with `retry_after`) is asked again after it, as the tool contract says; latency runs to the complete answer. The first repository's agents do not think in alternate 5-minute windows: the aggressive neighbour, and the others' latency in both kinds of window is the fairness evidence. | a stale answer, an error, a session that ends under its agent, a kill or not                                                                                                     |
| Idle offload  | Every second repository goes quiet for `--idle-ms` (`ULSP_WORKSPACE_IDLE`, default 4 min) plus a minute; its next answer is the reload latency, counted only when `ulsp daemon status` showed the workspace `evicted`.                                                                                                                                                                                                                                                                                                                                              | no idle period ends offloaded                                                                                                                                                    |
| Branch switch | Every 3 min, in turn, a repository that never idles checks out its newest other branch (else `HEAD~20`), then back; a session of the driver's own calls `settle` until nothing is pending.                                                                                                                                                                                                                                                                                                                                                                          | a switch not settled in 5 min                                                                                                                                                    |
| Daemon kill   | SIGKILL at 35 % and 70 % of the run. Every session [goes on](daemon.md#a-session-outlives-its-daemon): the first call after it starts a daemon, which loads from the cache. That call is the recovery latency.                                                                                                                                                                                                                                                                                                                                                      | a repository never served after a kill                                                                                                                                           |
| Upgrade       | At 8 %, `--upgrade-from`'s binary is replaced by `ULSP_BIN` with one rename, as `ulsp update` does. Old sessions keep asking for 20 s, then each agent restarts its session: the first one makes the old daemon hand off.                                                                                                                                                                                                                                                                                                                                           | old sessions not answered, no overlap (the new daemon complete as the cache's reader while the old one is its writer), the old daemon still running 2 min after its last session |
| Watch limit   | After the run, a daemon in its own user namespace whose `max_inotify_watches` is `--watch-limit` (the machine's limit is untouched) indexes the largest repository; an edit at the root and one in a deep directory must be answered. Needs passwordless sudo, `unshare` and `setpriv`, else a gap.                                                                                                                                                                                                                                                                 | the first index not settled in 10 min, not degraded, or an edit never answered in 90 s                                                                                           |

It runs on Linux only, needs at least two repositories (one floods, the rest supply the
idle cohort), and refuses root with `--watch-limit`; each is refused before anything
starts. A scenario that could not happen is a gap, never a pass: no idle period, no
planned switch (single-commit repositories), no watch-limit prerequisites. A scenario
that should have run and did not (a planned switch or kill that never happened, a
watch-limit daemon that never listened) fails. Each kill is judged on its own interval,
up to the next kill: a repository is served after it only by an answer to a request sent
after it. A cap is a cap: a request gets what is left of its scenario's time, an answer
later than that does not count, and a call that would be asked again after the run ends is
reported as cut short.

Writes `tmp/qa/<date>/daemon-soak.{json,md}` and the daemon's log. Results of the first
run, and the fairness decision they fed: [daemon-soak results](../research/2026-12-daemon-soak.md).

## The soak's memory gate

The soak gates the slope of the **anonymous RSS floor**: RssAnon (heap and stacks)
sampled every 5 s, the lowest sample of each 30 s window, least squares over the
windows after the first 20 % of the run — at most 1 MiB/min. VmRSS is recorded and
reported, not gated.

- **Anonymous, not VmRSS.** The rest of VmRSS is file-backed: the binary (its
  grammar tables are ~80 MB of demand-paged text), the mapped cache. Those pages
  are clean, bounded by the files' sizes, and the kernel reclaims them under
  pressure; they climb for minutes as queries touch more of them, which is not
  memory the process grows.
- **The floor, not every sample.** An edit storm keeps transients in flight — a new
  snapshot's search index, an integration — that come and go between samples; a
  slope over raw samples follows where the last spikes happened to land. The
  resting level under them is what a long-lived process keeps, and a leak raises
  it just the same.
- **From a settled level, not from the first minute.** A bulk index leaves every file's
  facts packed in the pages of a few threads. Saves then replace them file by file, and
  until most files were saved again nearly every such page still holds something live and
  stays, half empty: on this repository 40 MiB over 20 minutes, then flat. So the warm-up
  saves every file in small batches, pass after pass, until one raises the resting level
  by no more than 1 MiB/min allows for as many edits (10 MiB for 2,470 files). A level
  that still rises after 6 passes fails the run: that is a leak per edit. The report has
  the level after each pass. Measured on 2026-12-24 over 30 minutes from the bulk index,
  slope of the floor by ten minutes: 4.7, 1.1, -0.6 MiB/min.
- **Half an hour for a verdict.** Over ten minutes on a runner the slope of this server went
  from -0.2 to 1.7 MiB/min (five runs), and that of 1.6.0 from -0.3 to 0.9 (three), so a
  release would hang on luck. Over 27 and 30 minutes it was 0.2, 0.6 and 0.7. `deep.yml` takes
  30; ten are enough to look for something that grows by 3 or more.
- **The live heap beside it.** RSS also moves with what the allocator does about freed
  pages. So the bytes of the blocks in use are read before and after the storm, each time
  right after a checkpoint that has the last save, and once every question of the storm was
  asked: replaced rows gather until the next checkpoint (2 to 4 MiB in one of its 5 minutes'
  cycles here), and the first answer of each tool makes what stays (5 MiB). That takes up to
  5 minutes more at each end. They are read from
  mimalloc's own segments by a debugger (`scripts/qa/lib/live-heap.ts`), and held to the same
  1 MiB/min. RSS that grows over a flat live heap is holes, a purge delay, or what the row
  counts beside it: blocks that another thread freed and their owner did not take back, and
  the pages of threads that have ended. Both growing is a leak. Without Linux, gdb and
  passwordless sudo the check is a gap, not a pass. With them, a heap that cannot be read
  fails the run.

The p99 is judged over all calls, and a second table has it by tool, with each tool's calls
over the 300 ms: the clients ask every read-only tool in turn, so one slow tool of twelve is
the whole tail. They ask about two names in turn, the first source's own and one that one
source in ten writes (`scripts/qa/lib/questions.ts`): what has to look at 260 files costs
otherwise than what looks at 20. The JSON has what each call took under its tool (`callMs`).

A leak the soak would miss for being slow is the in-process guard's job:
`engine_mcp_memory_test` drives the soak's op mix and holds the live heap and the
checkpoint cadence on every PR.

## The corpus

Fetched rows are pinned by commit **and** tarball sha256: a re-generated archive or
a moved tag fails `fetch` loudly. Concurrent fetches can share the corpus cache.
Each checks its archive in a private staging directory and publishes a complete
generation. An explicit `bin/qa corpus fetch --pin <name>` refreshes the checkout
even when the commit is unchanged. Publication switches generations atomically,
and existing readers can keep using their previous generation. Review any
manifest diff as for a vendored dependency. Local rows are sibling checkouts of
the main checkout (resolved from a worktree too), and `self` is this tree.
Rows flagged `deep` are what `deep.yml` smokes; `scripts/lib/deep.test.ts` keeps the
two in step.

## The differential

codegraph is a dev-time comparison point only: never a runtime dependency, never in
the gate. It runs on its own scratch copy because `codegraph init` writes
`.codegraph/` into the tree it indexes. Symbols are compared as `path#shortName`
(ulsp's `A::b` and codegraph's `b` meet at `b`) and as files. Every difference in
the JSON gets triaged — ours wrong, theirs wrong, or both acceptable — and an
"ours wrong" becomes a failing test before its fix.

The verdicts are checked in as `tests/qa/differential/<repo>.json`, items sharing
a cause in one record with a one-sentence reason. An "ours wrong" names its `fix`:
the test that pins it or the issue tracking it. `scripts/qa/triage.test.ts` holds
every file to that, so the cutover gate (no open "ours wrong") is a lookup, not a
memory.

## Files that call a function

`bin/qa recall tokio okhttp` asks each repository about the functions that are defined exactly once
there and called from the most files: 50 free functions and 50 methods (`--names`). The files that
call one are found by a text search outside comments, strings and imports, by the rule of
[`bench/codegraph_bench.ts`](../../bench/codegraph_bench.ts), which asks one such question for each
project. Every column counts files, once for each function asked about:

| Column            | A file                                                                          |
| ----------------- | ------------------------------------------------------------------------------- |
| `files that call` | the text search finds a call in                                                 |
| `found`           | of those, `relations --allow-heuristic` names                                   |
| `proven`          | of those, named for a use whose target ulsp resolved                            |
| `by default`      | of those, `relations` lists with no flag                                        |
| `another use`     | ulsp names, where the name stands in another way: an import, a value, a comment |
| `no use`          | ulsp names, where the name does not stand at all                                |

It gates nothing. A text search takes `x.starts_with()` on a string for a call of the project's own
`starts_with`, so a method whose name a library has too looks missed in most of its files, rightly.
Read each file it prints as missed before you call it one: the free functions are the cleaner
number. `tmp/qa/<date>/recall.json` has every answer.

## Who calls it (`bin/qa callers`)

`bin/qa callers ../hono --as typescript --functions 150` is the comparison to quote, for neither tool made
the questions or the answers: scip-typescript is the TypeScript compiler and scip-python is Pyright. Half
of the questions are functions that another file calls, half are ones that no other file uses, where the
right answer is nothing. Same `--seed`, same questions.

- **An answer is a set of files**, without the defining one. A file is found when the index has a call there,
  and wrong when it has no use of the function there, nor of one that overrides it or that it overrides.
- **What only ulsp's guesses name has its own row.** ulsp marks them, so they are not counted as found.
- **Not judged**: a file that the index did not read, and a call that the index itself cannot tell, through
  `any` or an untyped Python argument. A tool that finds such a call is told that it is wrong.
- **The answers of both, question by question**, are in `tmp/qa/<date>/callers-<project>.json`: read what was
  missed there before you believe a percentage.

## What a rename writes (`bin/qa renames`)

`bin/qa renames ../hono --as typescript --symbols 300 --against <the last release>` previews the rename of
functions, methods, types and members that the SCIP index defines once, and applies none. It is the run
before a change to `engine/src/index/name_*.cpp` goes out: what a rename writes wrongly compiles often enough.

- **The symbol's** are the lines where the index has it, or one of its family: what overrides or implements the
  same method, and a class with its constructor. A base that is a library's makes no family.
- **A wrong line** is one that it writes, where the index has the name of others alone.
- **A line it says nothing of** is the symbol's by the index, and neither written nor listed as open. What the
  answer tells it leaves as it is, a string or a use of another, counts as not told.
- **Open without need** is listed and the symbol's all the same. One such line and the rename is refused until
  somebody has read it, so this number is what a stricter rule costs.
- **Not judged**: a line where the index has nothing of the name, the key of an object (`{ kind: 1 }`: the
  index does not say of which type), and what a long answer cut off.
- **Told wrongly**: members that the index does not say are one. A class that implements a type written in place
  (`type Escaped = { on: true }`, `class Node implements Escaped`), and most of what overrides a method in Python.

## After an edit (`bin/qa edited`)

`bin/qa edited django --files 40 --places 6 --seed 2` opens 40 files of a project, asks 13 things about each of six
names in every one (definition, references, rename, completion, who calls it, …), sends one line of comment for the end of
the file, as an editor does, and asks the same again. None of it may change, and nobody has to know what the right
answer is. An edited file is answered from its text and not from the index, and that is what an editor shows nearly always:
before 1.7 52 of 10,738 answers differed, with every test green.

- **What differs is printed whole**, each thing that only one of the two answers has, in
  `tmp/qa/<date>/edited/<project>.txt`. `not as before without the comment` is worse: taking the edit back did not bring the
  first answer back.
- **Use a new seed** to see whether a fix holds for more than the places it was made for.
- The edited answer may be the better one. Then the index is what has to change.

## The sweep (`bin/qa sweep`)

```bash
ULSP_BIN=build/release/ulsp bin/qa sweep --against 1.7.0              # all projects, 10 renames each
ULSP_BIN=build/release/ulsp bin/qa sweep redis django --against 1.7.0 --symbols 25
```

The names that the certain edges of a project use most are renamed by both builds, each in a copy of its own
with a server of its own: a preview, `apply`, what is other on the disk than before, and all of it put back
before the next. Uncertain uses are written too, so a line that only one wrote may be a guess. An answer that ran
out of time is asked again, as it says. `--against` takes a published version,
which it installs for the run, or a binary; so do `bin/qa big` and `bin/qa renames`.

Before 1.7 it found, with every test green, names that could no longer be renamed at all (`HttpContext`), uses
that a fix had lost (`$crate::Name`), and edits that depended on how much time was left. Those were in the
projects that a first sweep of half of them had left out: run all of them before the release's pull request.

- **Read each difference**: `tmp/qa/<date>/sweep/<project>.txt` has every line that only one of the two wrote, and
  what each says where one can rename a name and the other cannot. A line less is a use lost or a mistake mended,
  and ulsp cannot say which. So differences are no failure.
- **It fails** where an answer does not come or ends the server; where an answer says that it wrote nothing, or
  fewer files, than stand changed on the disk; where a file came, went or has another number of lines; and where not
  one rename of a project was written by both, for then nothing was compared. So it is where both are one binary.
- **Let the language judge what you cannot.** Nothing of a project is run here. For Go `go vet -atomic ./...` in a copy, with
  `GOTOOLCHAIN=local GOPROXY=off CGO_ENABLED=0`, type checks a rename and runs none of its code.
- `bin/qa renames` asks another question: whether the lines are right, by a compiler's index, on a project that has one.

## Ground truth (`bin/qa scip`)

Seven rows of the manifest have a `scip` field, one per language: fastapi (Python),
ripgrep (Rust), hono (TypeScript), rack (Ruby), chi (Go), javapoet (Java) and fmt (C++).
It pins the indexer's version, the downloads with their sha256, and the commands to run
on the scratch copy (made a git repo first: scip-python wants one). Ground truth
is the index's in-repo global symbols — locals and external symbols dropped. ulsp
answers over one `serve --lsp --no-daemon` session, settled first:

- **definitions**: `documentSymbol` lines vs SCIP definition lines, by path+line. A test that its
  title names (`it("adds", ...)`) is left out, for SCIP has no symbol for one; the run prints how many.
- **references**: `definition` at up to `--refs N` (default 2000) reference starts,
  sampled by hash so two runs ask the same questions; right when an answer lands on the
  definition of any symbol the index has at that place. It may have several: an import alias
  and its target, or at a C++ macro all that the expansion names (27 symbols at googletest's
  `EXPECT_EQ`), the macro among them. The run prints how many were right by another symbol.
  An answer that only points back at the place it was asked from is never right, whatever
  the index defines there. Where it has a definition and none elsewhere, as at Ruby's
  `@app = app`, there is nothing to go to: that is no question, and the run prints how many
  it left out.
- **references at their own name**, C++ alone: those whose name is written where they are,
  each held to its own target. More than half of fmt's references are written by a macro, so
  a miss at a name would hardly move the number above; this pair is pinned beside it.

**A corpus project's own build never runs on your machine.** rust-analyzer runs the build
scripts and procedural macros of ripgrep and of every crate its lockfile pins, so that row is
marked `runsProjectBuild` and `bin/qa scip` refuses it. `bin/check --deep` leaves it out and
says so at the end. `rust-truth.yml`, a machine thrown away after the job, is the one place that
passes `--allow-project-build`; `bin/release tag` starts it at each engine tag and
`release.yml` signs nothing until it is green. The other six only read the project:
`scripts/qa/project-build.ts` lists the commands that do and the options that keep them so
(`javac -proc:none`, `GOPROXY=off`), and a manifest row with any other command must be marked.
`scripts/project-build.test.ts` holds all of it.

Both are split by SCIP symbol kind (type, function, term, parameter, …): the
overall number hides that ulsp does not resolve parameters yet. A document with no
`position_encoding` is read as UTF-16 (the TypeScript-based indexers leave it unset).
More than one point below [`tests/corpus/scip/baseline.json`](../../tests/corpus/scip/baseline.json)
exits 1; the JSON lists every missed reference with what ulsp answered.

The last table of a run says how many uses SCIP has and how many of them a certain edge covers, a
candidate alone, or none, by the kind of what is used (`scip-uses.ts`). It is the other half of the
edges' precision: a call that has no edge is wrong nowhere, and go to definition may still find it
by syntax. It is printed and in the JSON report, not gated.

The number of certain edges SCIP confirms (`certain.confirmed`) is pinned too, and red when it
falls by more than one per cent. Precision does not see a proof become a guess: shortly before
1.0 a change made guesses of 129 certain edges of javapoet. The confirmed ones fell from 1726 to
1693, and precision stayed at 0.984.

Of Rust, SCIP has the code of the default features alone. ripgrep's PCRE2 code is under
`#[cfg(feature = "pcre2")]`, and its 16 uses that ulsp proves count as wrong. Each was read at its
line and is right. So a run prints 99.6 % for the certain edges, 11,439 of 11,485; the pin stays at
the 0.997 they come to without those 16.

**Certain edges** are held to more: once a row's `adjusted` precision meets 0.95, the plan's
target, it may not fall under it again. C++ (fmt, scip-clang) has another rule, as SCIP says
nothing there of code that depends on a template's parameters, nor mostly of a macro no file
uses, and `adjusted` counts all of that wrong:

- of the certain edges SCIP has an opinion on, 0.99 must be right;
- the share it has none on may not grow by more than a point. Such an edge is not judged,
  which is not to say right, so a wrong one shows only there.
  [scip-samples.md](scip-samples.md) has the edges read by hand, and how to draw more.

`raw` and `adjusted` of that row are still printed, and pinned within a point like any number.

In TypeScript the key of an object literal (`return { status: 1 }` in a function that returns a `Row`)
is a write of `Row.status` to ulsp. scip-typescript declares such a key as a thing of its own
(`status0:`) and says nowhere which member it fills, so the edge is not judged, and the run prints how
many there are. The 57 of hono were asked of the TypeScript compiler on 2026-12-25: all are right.

## dz's `explore` regexes

`scripts/qa/mcp/explore-format.ts` holds dz's parser regexes copied as data, with
their source commit. When `explore` ships, `bin/qa mcp` runs them over its answer.
If dz changes them, re-copy in the PR that changes our output — never loosen ours.
