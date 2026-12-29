# Compared with CodeGraph

ulsp 1.5.0 and [CodeGraph](https://github.com/colbymchenry/codegraph) 1.6.7, on six of the seven
repositories CodeGraph's own README measures itself on. Measured 2026-12-28 on one machine with 4 processors.
The better one of a row is bold, where the difference is more than a tenth. The last two rows are of ulsp 1.6.0 and
2026-12-29, on six projects of which two are the same.

| What                                                                                          | ulsp                 | CodeGraph         |
| --------------------------------------------------------------------------------------------- | -------------------- | ----------------- |
| [Memory with six projects open](#memory-with-several-projects-open), already indexed          | **269 MB**           | 1,049 MB          |
| [First answer from no index](#from-no-index-to-the-first-answer), smallest project to largest | **0.37 s to 6.02 s** | 2.02 s to 29.66 s |
| [Processor time](#processor-time) until that answer, on Django                                | **16.6 s**           | 87.3 s            |
| [Processor time](#processor-time) until that answer, on Alamofire                             | 10.4 s               | **7.7 s**         |
| [Answers on Gin](#answers-before-codegraphs-first) by the time of CodeGraph's first           | **986**              | 1                 |
| [Search](#once-everything-is-indexed) once everything is indexed                              | **0.4 ms**           | 1.3 ms            |
| [Explore](#once-everything-is-indexed) once everything is indexed                             | 9.0 ms               | **7.4 ms**        |
| [Who calls this?](#once-everything-is-indexed) once everything is indexed                     | 2.0 ms               | **0.9 ms**        |
| [Six agents at once](#six-agents-at-once), 348 questions                                      | 0.55 s               | 0.57 s            |
| [Files that call a function](#who-calls-a-function), found, all six projects together         | 89.6 %               | 84.6 %            |
| [Files named](#who-calls-a-function) that do not use it                                       | **2.3 %**            | 5.7 %             |

**Where CodeGraph is ahead:** once everything is indexed, it lists callers and explores faster for one agent. For
six that ask at once the two are level. On Alamofire it needs less processor time for its index, which has a
quarter of the files. It also lists its uses without being asked, where ulsp leaves out the ones it only guessed
(`--allow-heuristic` lists those, and was on here, but for the last two rows). On three of the six projects it finds more
of the calling files, and on questions that had not come up while ulsp was built the two are level.

## Memory with several projects open

One agent in each project, opened one after another, every project indexed earlier. Every process of a tool is
counted. Median of 4 rounds; the last row is one reading, from the first round.

| Projects open | Opened last                 | ulsp                 | CodeGraph              |
| ------------- | --------------------------- | -------------------- | ---------------------- |
| 1             | Gin                         | 77 MB, 3 processes   | 230 MB, 5 processes    |
| 2             | Alamofire                   | 96 MB, 5 processes   | 374 MB, 10 processes   |
| 3             | Excalidraw                  | 145 MB, 7 processes  | 534 MB, 15 processes   |
| 4             | OkHttp                      | 177 MB, 9 processes  | 693 MB, 20 processes   |
| 5             | Tokio                       | 205 MB, 11 processes | 850 MB, 25 processes   |
| 6             | Django                      | 269 MB, 13 processes | 1,049 MB, 30 processes |
| 6             | a minute without a question | 271 MB, 13 processes | 1,047 MB, 30 processes |

- No round was more than 3 MB from the median for CodeGraph, or 2 MB for ulsp.
- **Why:** all agents share one ulsp daemon, and each adds two small processes that connect it. CodeGraph
  starts five processes for each project, one of them a daemon of its own.
- **Right after indexing, ulsp holds more.** When nothing was indexed before, its daemon builds each index
  itself and keeps the memory that took: up to 869 MB for the six with 1.3.0, not measured again since. After
  its next start it is back at the numbers above. CodeGraph has no such case: `codegraph init` is a process of
  its own, and ends.

## From no index to the first answer

**Where both named every file, ulsp answered first: 1.2x sooner on Alamofire to 5.4x on Gin.** The
time runs from the `init` command to the answer to one question, asked in a new process. Median of 5 rounds
(fastest to slowest).

| Repository                                                               | Language        | ulsp                      | CodeGraph                    | ulsp faster by |
| ------------------------------------------------------------------------ | --------------- | ------------------------- | ---------------------------- | -------------- |
| [Gin](https://github.com/gin-gonic/gin/tree/27797b155561)                | Go              | 0.37 s (0.36 s to 0.41 s) | 2.02 s (1.98 s to 2.05 s)    | 5.4x           |
| [Alamofire](https://github.com/Alamofire/Alamofire/tree/e2b7fd322870)    | Swift           | 2.82 s (2.81 s to 2.83 s) | 3.28 s (3.22 s to 3.40 s)    | 1.2x           |
| [Excalidraw](https://github.com/excalidraw/excalidraw/tree/c2afe49b0c37) | TypeScript      | 2.96 s (2.95 s to 2.97 s) | 13.47 s (12.93 s to 13.91 s) | 4.5x           |
| [OkHttp](https://github.com/square/okhttp/tree/2fe847b8d81f)             | Kotlin and Java | 1.75 s (1.74 s to 1.76 s) | 9.02 s (8.67 s to 9.07 s)    | 5.2x           |
| [Tokio](https://github.com/tokio-rs/tokio/tree/5b726c6fd0b0)             | Rust            | 2.48 s (2.47 s to 2.49 s) | 8.21 s (8.14 s to 8.25 s)    | not claimed    |
| [Django](https://github.com/django/django/tree/bb4be85f88aa)             | Python          | 6.02 s (6.00 s to 6.08 s) | 29.66 s (29.37 s to 29.88 s) | 4.9x           |

The question is "what calls this function?". The files that call it are read from the source by a third way,
neither tool's: a text search outside comments and strings.

| Repository | Function              | Files that call it | ulsp names | Proved   | By default | CodeGraph names | Files indexed: ulsp | CodeGraph |
| ---------- | --------------------- | ------------------ | ---------- | -------- | ---------- | --------------- | ------------------- | --------- |
| Gin        | `SetMode`             | 14                 | 14         | 14 of 14 | 14         | 14              | 128                 | 116       |
| Alamofire  | `concurrentlyPerform` | 2                  | 2          | 2 of 2   | 2          | 2               | 490                 | 118       |
| Excalidraw | `vectorFromPoint`     | 15                 | 15         | 15 of 15 | 15         | 15              | 1,098               | 877       |
| OkHttp     | `immutableListOf`     | 4                  | 4          | 4 of 4   | 4          | 4               | 767                 | 710       |
| Tokio      | `sleep_until`         | 12                 | 12         | 5 of 12  | 5          | 11 and 1 more   | 883                 | 835       |
| Django     | `get_fixed_timezone`  | 17                 | 17         | 17 of 17 | 17         | 17              | 3,568               | 3,031     |

- **Proved** counts the files where ulsp resolved the use. CodeGraph's list carries no such mark.
- **By default** is what ulsp lists without `--allow-heuristic`: the uses it proved, and those of a name that
  only one declaration has. On Tokio that leaves out 7 of the 12.
- **"More"** is a file that names the function without calling it, such as one that exports it again.
- **Tokio:** the call that CodeGraph leaves out (`tokio/tests/async_send_sync.rs`) is written inside a macro,
  so missing it is arguable. No speed is claimed, because its answer is not whole.

## Processor time

What all processes of a tool used of the processors in the runs above, from `init` to the first answer, a daemon
it left running included. Median of 5 rounds; no round was more than 3% from it.

| Repository | ulsp    | CodeGraph | CodeGraph's, as a multiple |
| ---------- | ------- | --------- | -------------------------- |
| Gin        | 1.00 s  | 3.97 s    | 4.0x                       |
| Alamofire  | 10.41 s | 7.71 s    | 0.7x                       |
| Excalidraw | 8.02 s  | 34.67 s   | 4.3x                       |
| OkHttp     | 4.86 s  | 22.18 s   | 4.6x                       |
| Tokio      | 5.94 s  | 21.25 s   | 3.6x                       |
| Django     | 16.61 s | 87.25 s   | 5.3x                       |

- **Both work on several files at once.** Over the whole run ulsp kept 2.4 to 3.7 of the 4 processors busy, and
  CodeGraph 2.0 to 2.9.
- **Alamofire:** ulsp indexes 490 files there and CodeGraph 118. Most of the others are the generated HTML pages
  under `docs/`. ulsp indexes more files than CodeGraph on each of the six.

## Answers before CodeGraph's first

Both start on Gin with no index. While CodeGraph gets to its first answer, ulsp gives that same answer, opens
one agent's session, and answers one question after another, never two at once.

| Round | CodeGraph's first answer | ulsp's first answer | Answers from ulsp by then |
| ----- | ------------------------ | ------------------- | ------------------------- |
| 1     | 2.01 s                   | 0.39 s              | 979                       |
| 2     | 1.99 s                   | 0.37 s              | **986** (the median)      |
| 3     | 1.99 s                   | 0.37 s              | 985                       |
| 4     | 2.03 s                   | 0.36 s              | 1,041                     |
| 5     | 2.01 s                   | 0.36 s              | 1,023                     |

- **The questions** are four kinds in turn, over every function Gin defines exactly once, in alphabetical
  order: where is it, show it, what calls it, what breaks if it changes. No question comes twice.
- **"Nothing calls it" and "0 dependents" count as answers.** 358 of the 986 say so; the other 628 found
  something. A text search finds the name nowhere else for 356 of the 358. For the other two (`IsType` and
  `Number`) ulsp adds "+1 uncertain".
- **Not counted:** 9 replies in each round that say several things share the name, and ask which one is
  meant.
- [All 986 answers](early-answers-gin.tsv), with their times.
- This is one small project, starting from nothing. Once its index is there, CodeGraph answers in milliseconds
  too.

How long one answer took in the median round, once ulsp had its index: 0.3 ms for "where is it", 1.9 ms for "show
it", 1.7 ms for "what calls it" and 1.7 ms for "what breaks if it changes". This is Gin alone, the smallest of the
six. The [next section](#once-everything-is-indexed) has the times over all six.

## Once everything is indexed

With all six projects open, 20 functions in each, the same questions to both, four rounds. Median of the
questions that both answered.

| Question            | ulsp                               | CodeGraph                          |
| ------------------- | ---------------------------------- | ---------------------------------- |
| Explore a name      | 9.0 ms, one in twenty over 44.4 ms | 7.4 ms, one in twenty over 20.3 ms |
| Search for a name   | 0.4 ms, one in twenty over 1.0 ms  | 1.3 ms, one in twenty over 5.5 ms  |
| Who calls this name | 2.0 ms, one in twenty over 5.7 ms  | 0.9 ms, one in twenty over 3.1 ms  |

- **Left out:** 12 of the 120 "who calls this name" questions. To 10 of them ulsp says that several things
  share the name and asks which one is meant; for 2, CodeGraph does not know the name.
- **Only the time** was compared here, not what the answers hold: `explore` answers with source code, and the
  two pick different parts of it.

### Six agents at once

From the second round on, each of the six agents then asks its questions again, all six at the same time: the 348 of
the 360 that both tools answered in the first round, and every reply is checked to be an answer. The clock stops
when the last agent has its last one. Median of 3 rounds.

|                                               | ulsp       | CodeGraph |
| --------------------------------------------- | ---------- | --------- |
| 348 questions of six agents at once           | 0.55 s     | 0.57 s    |
| Processor time for them                       | **1.56 s** | 1.87 s    |
| Processor time in a minute with nobody asking | 0.18 s     | 0.24 s    |

- **ulsp answers them all from one process,** on several threads. CodeGraph has a daemon for each project.
- **The minute** was measured once, in the first round. A run of the same day had 0.28 s to 0.26 s, so there is no
  winner in it.

## Who calls a function

Both tools are asked which other files call a function, and neither tool judges the answer: the calls are those that the
index of the language's own compiler or checker has, [scip-typescript](https://github.com/sourcegraph/scip-typescript)
and [scip-python](https://github.com/sourcegraph/scip-python). Half of the functions drawn have a caller in another file,
half have none, and there the right answer is nothing. ulsp was built from the code of 1.6.0 before its version was set.

| Project                                                                  | Language   | Questions | ulsp finds          | CodeGraph finds | ulsp names wrongly | CodeGraph names wrongly |
| ------------------------------------------------------------------------ | ---------- | --------- | ------------------- | --------------- | ------------------ | ----------------------- |
| [Hono](https://github.com/honojs/hono/tree/4eb101dd03e6)                 | TypeScript | 361       | 94.5 %, 415 of 439  | 77.9 %, 342     | 0.0 %, 0 of 471    | 6.0 %, 26 of 430        |
| [Zod](https://github.com/colinhacks/zod/tree/b500a2ee9513)               | TypeScript | 400       | 81.1 %, 979 of 1207 | 66.4 %, 802     | 7.1 %, 75 of 1056  | 9.0 %, 80 of 892        |
| [Excalidraw](https://github.com/excalidraw/excalidraw/tree/c2afe49b0c37) | TypeScript | 400       | 97.6 %, 722 of 740  | 94.2 %, 697     | 0.0 %, 0 of 729    | 1.8 %, 13 of 720        |
| [tRPC](https://github.com/trpc/trpc/tree/31f6bb68c80c)                   | TypeScript | 400       | 94.5 %, 810 of 857  | 95.2 %, 816     | 0.7 %, 6 of 827    | 1.4 %, 12 of 874        |
| [Django](https://github.com/django/django/tree/bb4be85f88aa)             | Python     | 400       | 86.4 %, 432 of 500  | 91.0 %, 455     | 2.4 %, 11 of 457   | 16.5 %, 93 of 563       |
| [Scrapy](https://github.com/scrapy/scrapy/tree/686e4eb6b65b)             | Python     | 400       | 88.6 %, 499 of 563  | 94.3 %, 531     | 0.2 %, 1 of 502    | 1.1 %, 6 of 551         |

- **The draw is a fresh one.** What ulsp missed of earlier draws was read, and some of it fixed for 1.6, so these
  questions were drawn when that was done (`--seed 4`). 1,112 of the 2,361 had come up before all the same: a project has
  only so many functions that another file calls. On the other 1,249 alone the two are level: ulsp finds 88.8 % and
  CodeGraph 88.9 %.
- **Scrapy had no part in that work.** It was chosen before anything was counted on it, and CodeGraph finds more there,
  as it does on tRPC and Django.
- **ulsp marks what it only guessed,** and none of that is counted here. With it, it finds 96.6 % of the files, and
  49.4 % of what it names is wrong.
- **What ulsp misses** is mostly a method called on a value whose type it does not know, such as what a function with
  several signatures gives. On Django 25 of the 68 files are of one method, `self.client.force_login(user)` in the
  tests.
- **Some of what counts as wrong is right,** for both: where a module hands on a function of another one, as Zod's
  `z.config()` or its `export { _void as void }`, the index files the call elsewhere.
  On Zod, each of ulsp's 75 wrong files has a call of that name, or of the one it is exported by.
- **Flask was left out.** Its package is under `src/`, where scip-python does not find what the tests import, so it calls
  half of what either tool names wrong, `@app.route("/")` among it.

## How it was measured

- **Scripts:** [`codegraph_bench.ts`](../../bench/codegraph_bench.ts) for the first answer,
  [`open_projects_bench.ts`](../../bench/open_projects_bench.ts) for memory and the times once indexed,
  [`early_answers_bench.ts`](../../bench/early_answers_bench.ts) for the answers before CodeGraph's first.
- **Machine:** a runner of GitHub's, Intel Xeon Platinum 8573C, 4 processors, 16 GB, Linux 7.0, with nothing else to do.
  Neither tool was held to a number of processors, because CodeGraph sizes its workers to the machine it finds.
- **Each run that starts from no index** gets a fresh copy of the repository, a home directory of its own and
  no process left from the run before. For memory and the times once indexed, each tool indexes the six
  projects once, and every round starts its processes anew on those indexes.
- **The tools run one at a time.** The other one goes first every round, except in the race for answers, where
  CodeGraph's time has to be known first.
- **An index that is not finished gains nothing:** for the first answer, the clock stops at the answer, and a
  run is refused when an index reports a failure or the same question gets another answer half a second later.
  Every round has to give the same answer as the first. In the race for answers, only a reply that ulsp marks
  as whole counts.
- **Memory** is PSS, read from Linux 6 seconds after an answer: a page that several processes share is split
  between them, so nothing counts twice. 1 MB is 1,000,000 bytes.
- **Processor time** is user and system time: of each command, with the processes it waited for, and of those
  that still run when the answer is there, from `/proc`.
- **ulsp:** built on the runner by the recipe of the release, from the code of 1.5.0 before its version was set,
  and put in the place of the binary that `npm i -g @developerz.ai/ulsp` installs; then `ulsp init`. **CodeGraph:** `npm i -g @colbymchenry/codegraph`,
  then `codegraph init --yes`, telemetry off, and its `search` and `callers` tools switched on for agents. Both
  through their npm launchers.
- **Questions** are picked by a rule in the bench, not by hand. For the first answer: of the functions defined
  exactly once, whose name has more than one word and stands for nothing else, the one the most files call, 20
  at most, a plain function before a method. That leaves only 2 to 4 files to find on Alamofire and OkHttp.
- **CodeGraph's native parser** is in use on such a runner: `codegraph-kernel.node` was mapped by its processes while
  they indexed Django, in a run of its own with the same 63,061 nodes.
- **The race in our video** is Gin, from an earlier run: the smallest by files indexed, among those both answered in full
  and where CodeGraph needed at least 2 s.

## Earlier runs

On a machine with 8 older processors that other work shares, so no time here compares with one above.

**ulsp 1.3.0, 2026-12-26.** A video or a post that says 294 MB, 1,074 MB or 579 answers shows these.

- **Memory with six projects open:** ulsp 68, 92, 142, 185, 230 and 294 MB; CodeGraph 225, 369, 535, 712, 875
  and 1,074 MB.
- **From no index to the first answer:** ulsp 0.54 s on Gin to 6.31 s on Django, CodeGraph 3.62 s to 42.44 s.
- **Answers before CodeGraph's first:** 579, in 3.35 s.
- **Once indexed:** explore 23.7 ms to CodeGraph's 16.0 ms, search 1.1 to 3.3, callers 5.9 to 2.5.
- **What 1.3.0 only guessed:** both files on Alamofire and all 12 on Tokio.
- [The page as it was](https://github.com/developerz-ai/universal-lsp/blob/257be69f/docs/engine/compared-with-codegraph.md),
  with the runs of 1.2.0: 422 MB, 1,198 MB, 460 answers.

## What this does not show

- **A day of edits.** Both keep their index and take in only what changed. That was not measured here.
- **VS Code,** the seventh and largest repository in CodeGraph's table. It was left out for its running
  time.
- **How well an agent works with either.** CodeGraph publishes such a benchmark in its README.
- One question for each repository, in the tables of times, is a check that the index works, not a measure of quality.

## Run it yourself

```bash
# X.Y.Z: the versions at the top of this page
npm i -g @developerz.ai/ulsp@X.Y.Z @colbymchenry/codegraph@X.Y.Z
git clone https://github.com/gin-gonic/gin checkouts/gin   # and the others above, at their commits
tools=(--ulsp "$(which ulsp)" --codegraph "$(which codegraph)")
bun run bench/codegraph_bench.ts checkouts --repos gin "${tools[@]}"
bun run bench/open_projects_bench.ts checkouts --repos gin "${tools[@]}"   # Linux only
bun run bench/early_answers_bench.ts checkouts/gin "${tools[@]}"           # Linux only
bin/qa callers checkouts/hono --as typescript --seed 4   # who calls a function: a checkout of this repository
```

Something wrong or unfair here? [Open an issue](https://github.com/developerz-ai/universal-lsp/issues) and it gets corrected on this page.
