# Compared with CodeGraph

ulsp 1.5.0 and [CodeGraph](https://github.com/colbymchenry/codegraph) 1.6.7, on six of the seven
repositories CodeGraph's own README measures itself on. Measured 2026-12-28 on one machine with 4 processors.
The better one of a row is bold, where the difference is more than a tenth.

| What                                                                                          | ulsp                 | CodeGraph         |
| --------------------------------------------------------------------------------------------- | -------------------- | ----------------- |
| [Memory with six projects open](#memory-with-several-projects-open), already indexed          | **269 MB**           | 1,045 MB          |
| [First answer from no index](#from-no-index-to-the-first-answer), smallest project to largest | **0.30 s to 4.93 s** | 1.76 s to 26.01 s |
| [Processor time](#processor-time) until that answer, on Django                                | **13.3 s**           | 73.9 s            |
| [Processor time](#processor-time) until that answer, on Alamofire                             | 8.1 s                | **6.3 s**         |
| [Answers on Gin](#answers-before-codegraphs-first) by the time of CodeGraph's first           | **846**              | 1                 |
| [Search](#once-everything-is-indexed) once everything is indexed                              | **0.4 ms**           | 1.2 ms            |
| [Explore](#once-everything-is-indexed) once everything is indexed                             | 9.3 ms               | **6.6 ms**        |
| [Who calls this?](#once-everything-is-indexed) once everything is indexed                     | 2.3 ms               | **0.8 ms**        |
| [Six agents at once](#six-agents-at-once), 360 questions                                      | 0.62 s               | **0.53 s**        |
| [A minute with nobody asking](#six-agents-at-once), processor time                            | 0.28 s               | 0.26 s            |

**Where CodeGraph is ahead:** once everything is indexed, it finds callers and explores faster, for one agent and
for six at once. On Alamofire it needs less processor time for its index, which has a quarter of the files. It also lists
its uses without being asked, where ulsp leaves out the ones it only guessed (`--allow-heuristic` lists those,
and was on here).

## Memory with several projects open

One agent in each project, opened one after another, every project indexed earlier. Every process of a tool is
counted. Median of 3 rounds; the last row is one reading, from the first round.

| Projects open | Opened last                 | ulsp                 | CodeGraph              |
| ------------- | --------------------------- | -------------------- | ---------------------- |
| 1             | Gin                         | 76 MB, 3 processes   | 230 MB, 5 processes    |
| 2             | Alamofire                   | 95 MB, 5 processes   | 374 MB, 10 processes   |
| 3             | Excalidraw                  | 144 MB, 7 processes  | 533 MB, 15 processes   |
| 4             | OkHttp                      | 177 MB, 9 processes  | 697 MB, 20 processes   |
| 5             | Tokio                       | 205 MB, 11 processes | 850 MB, 25 processes   |
| 6             | Django                      | 269 MB, 13 processes | 1,045 MB, 30 processes |
| 6             | a minute without a question | 270 MB, 13 processes | 1,038 MB, 30 processes |

- No round was more than 9 MB from the median for CodeGraph, or 1 MB for ulsp.
- **Why:** all agents share one ulsp daemon, and each adds two small processes that connect it. CodeGraph
  starts five processes for each project, one of them a daemon of its own.
- **Right after indexing, ulsp holds more.** When nothing was indexed before, its daemon builds each index
  itself and keeps the memory that took: up to 869 MB for the six with 1.3.0, not measured again since. After
  its next start it is back at the numbers above. CodeGraph has no such case: `codegraph init` is a process of
  its own, and ends.

## From no index to the first answer

**Where both named every file, ulsp answered first: 1.3x sooner on Alamofire to 5.9x on Gin.** The
time runs from the `init` command to the answer to one question, asked in a new process. Median of 5 rounds
(fastest to slowest).

| Repository                                                               | Language        | ulsp                      | CodeGraph                    | ulsp faster by |
| ------------------------------------------------------------------------ | --------------- | ------------------------- | ---------------------------- | -------------- |
| [Gin](https://github.com/gin-gonic/gin/tree/27797b155561)                | Go              | 0.30 s (0.30 s to 0.34 s) | 1.76 s (1.75 s to 1.85 s)    | 5.9x           |
| [Alamofire](https://github.com/Alamofire/Alamofire/tree/e2b7fd322870)    | Swift           | 2.21 s (2.20 s to 2.25 s) | 2.77 s (2.75 s to 2.79 s)    | 1.3x           |
| [Excalidraw](https://github.com/excalidraw/excalidraw/tree/c2afe49b0c37) | TypeScript      | 2.35 s (2.35 s to 2.40 s) | 11.18 s (10.76 s to 11.38 s) | 4.8x           |
| [OkHttp](https://github.com/square/okhttp/tree/2fe847b8d81f)             | Kotlin and Java | 1.43 s (1.41 s to 1.44 s) | 8.07 s (7.90 s to 8.19 s)    | 5.6x           |
| [Tokio](https://github.com/tokio-rs/tokio/tree/5b726c6fd0b0)             | Rust            | 2.08 s (2.07 s to 2.10 s) | 7.42 s (7.09 s to 7.53 s)    | not claimed    |
| [Django](https://github.com/django/django/tree/bb4be85f88aa)             | Python          | 4.93 s (4.90 s to 5.10 s) | 26.01 s (25.69 s to 26.13 s) | 5.3x           |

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
it left running included. Median of 5 rounds; no round was more than 5% from it.

| Repository | ulsp    | CodeGraph | CodeGraph's, as a multiple |
| ---------- | ------- | --------- | -------------------------- |
| Gin        | 0.79 s  | 3.26 s    | 4.2x                       |
| Alamofire  | 8.08 s  | 6.27 s    | 0.8x                       |
| Excalidraw | 6.22 s  | 28.00 s   | 4.5x                       |
| OkHttp     | 3.86 s  | 18.45 s   | 4.8x                       |
| Tokio      | 4.83 s  | 18.95 s   | 3.9x                       |
| Django     | 13.25 s | 73.86 s   | 5.6x                       |

- **Both work on several files at once.** Over the whole run ulsp kept 2.3 to 3.7 of the 4 processors busy, and
  CodeGraph 1.9 to 2.8.
- **Alamofire:** ulsp indexes 490 files there and CodeGraph 118. Most of the others are the generated HTML pages
  under `docs/`. ulsp indexes more files than CodeGraph on each of the six.

## Answers before CodeGraph's first

Both start on Gin with no index. While CodeGraph gets to its first answer, ulsp gives that same answer, opens
one agent's session, and answers one question after another, never two at once.

| Round | CodeGraph's first answer | ulsp's first answer | Answers from ulsp by then |
| ----- | ------------------------ | ------------------- | ------------------------- |
| 1     | 1.76 s                   | 0.30 s              | 831                       |
| 2     | 1.76 s                   | 0.30 s              | 826                       |
| 3     | 1.78 s                   | 0.30 s              | **846** (the median)      |
| 4     | 1.85 s                   | 0.32 s              | 869                       |
| 5     | 1.92 s                   | 0.30 s              | 927                       |

- **The questions** are four kinds in turn, over every function Gin defines exactly once, in alphabetical
  order: where is it, show it, what calls it, what breaks if it changes. No question comes twice.
- **"Nothing calls it" and "0 dependents" count as answers.** 331 of the 846 say so; the other 515 found
  something. A text search finds the name nowhere else for 329 of the 331. For the other two (`IsType` and
  `Number`) ulsp adds "+1 uncertain".
- **Not counted:** 8 or 9 replies in each round that say several things share the name, and ask which one is
  meant.
- [All 846 answers](early-answers-gin.tsv), with their times.
- This is one small project, starting from nothing. Once its index is there, CodeGraph answers in milliseconds
  too.

How long one answer took in the median round, once ulsp had its index: 0.3 ms for "where is it", 2.2 ms for "show
it", 1.8 ms for "what calls it" and 1.9 ms for "what breaks if it changes". This is Gin alone, the smallest of the
six. The [next section](#once-everything-is-indexed) has the times over all six.

## Once everything is indexed

With all six projects open, 20 functions in each, the same questions to both, three rounds. Median of the
questions that both answered.

| Question            | ulsp                               | CodeGraph                          |
| ------------------- | ---------------------------------- | ---------------------------------- |
| Explore a name      | 9.3 ms, one in twenty over 38.4 ms | 6.6 ms, one in twenty over 17.6 ms |
| Search for a name   | 0.4 ms, one in twenty over 0.8 ms  | 1.2 ms, one in twenty over 4.7 ms  |
| Who calls this name | 2.3 ms, one in twenty over 7.7 ms  | 0.8 ms, one in twenty over 2.7 ms  |

- **Left out:** 12 of the 120 "who calls this name" questions. To 10 of them ulsp says that several things
  share the name and asks which one is meant; for 2, CodeGraph does not know the name.
- **Only the time** was compared here, not what the answers hold: `explore` answers with source code, and the
  two pick different parts of it.

### Six agents at once

After that each of the six agents asks its 60 questions again, all six at the same time. The clock stops when the
last one has its last answer. Median of 3 rounds.

|                                               | ulsp   | CodeGraph |
| --------------------------------------------- | ------ | --------- |
| 360 questions of six agents at once           | 0.62 s | 0.53 s    |
| Processor time for them                       | 1.65 s | 1.71 s    |
| Processor time in a minute with nobody asking | 0.28 s | 0.26 s    |

- **ulsp answers them all from one process,** on several threads. CodeGraph has a daemon for each project.
- The minute was measured in the first round alone.

## How it was measured

- **Scripts:** [`codegraph_bench.ts`](../../bench/codegraph_bench.ts) for the first answer,
  [`open_projects_bench.ts`](../../bench/open_projects_bench.ts) for memory and the times once indexed,
  [`early_answers_bench.ts`](../../bench/early_answers_bench.ts) for the answers before CodeGraph's first.
- **Machine:** a runner of GitHub's, AMD EPYC 9V74, 4 processors, 16 GB, Linux 7.0, with nothing else to do.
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
- One question for each repository is a check that the index works, not a measure of quality.

## Run it yourself

```bash
# X.Y.Z: the versions at the top of this page
npm i -g @developerz.ai/ulsp@X.Y.Z @colbymchenry/codegraph@X.Y.Z
git clone https://github.com/gin-gonic/gin checkouts/gin   # and the others above, at their commits
tools=(--ulsp "$(which ulsp)" --codegraph "$(which codegraph)")
bun run bench/codegraph_bench.ts checkouts --repos gin "${tools[@]}"
bun run bench/open_projects_bench.ts checkouts --repos gin "${tools[@]}"   # Linux only
bun run bench/early_answers_bench.ts checkouts/gin "${tools[@]}"           # Linux only
```

Something wrong or unfair here? [Open an issue](https://github.com/developerz-ai/universal-lsp/issues) and it gets corrected on this page.
