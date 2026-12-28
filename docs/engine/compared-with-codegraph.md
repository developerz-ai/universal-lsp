# Compared with CodeGraph

ulsp 1.3.0 and [CodeGraph](https://github.com/colbymchenry/codegraph) 1.6.7, on six of the seven
repositories CodeGraph's own README measures itself on. Measured 2026-12-26 on one machine.

| What                                                                                          | ulsp             | CodeGraph         |
| --------------------------------------------------------------------------------------------- | ---------------- | ----------------- |
| [Memory with six projects open](#memory-with-several-projects-open), already indexed          | 294 MB           | 1,074 MB          |
| [First answer from no index](#from-no-index-to-the-first-answer), smallest project to largest | 0.54 s to 6.31 s | 3.62 s to 42.44 s |
| [Answers on Gin](#answers-before-codegraphs-first) by the time of CodeGraph's first           | 579              | 1                 |
| [Who calls this?](#once-everything-is-indexed) once everything is indexed                     | 5.9 ms           | **2.5 ms**        |
| [Explore](#once-everything-is-indexed) once everything is indexed                             | 23.7 ms          | **16.0 ms**       |
| [Search](#once-everything-is-indexed) once everything is indexed                              | 1.1 ms           | 3.3 ms            |

**Where CodeGraph is ahead:** once everything is indexed, it finds callers and explores faster. It also lists
its uses without being asked, where ulsp leaves out the ones it only guessed (`--allow-heuristic` lists those,
and was on here).

## Memory with several projects open

One agent in each project, opened one after another, every project indexed earlier. Every process of a tool is
counted. Median of 3 rounds; the last row is one reading, from the first round.

| Projects open | Opened last                 | ulsp                 | CodeGraph              |
| ------------- | --------------------------- | -------------------- | ---------------------- |
| 1             | Gin                         | 68 MB, 3 processes   | 225 MB, 5 processes    |
| 2             | Alamofire                   | 92 MB, 5 processes   | 369 MB, 10 processes   |
| 3             | Excalidraw                  | 142 MB, 7 processes  | 535 MB, 15 processes   |
| 4             | OkHttp                      | 185 MB, 9 processes  | 712 MB, 20 processes   |
| 5             | Tokio                       | 230 MB, 11 processes | 875 MB, 25 processes   |
| 6             | Django                      | 294 MB, 13 processes | 1,074 MB, 30 processes |
| 6             | a minute without a question | 294 MB, 13 processes | 1,055 MB, 30 processes |

- No round was more than 10 MB from the median for CodeGraph, or 1 MB for ulsp.
- **Why:** all agents share one ulsp daemon, and each adds two small processes that connect it. CodeGraph
  starts five processes for each project, one of them a daemon of its own.
- **Right after indexing, ulsp holds more.** When nothing was indexed before, its daemon builds each index
  itself and keeps the memory that took: 94, 159, 351, 470, 608 and 869 MB, and 869 MB a minute later. After
  its next start it is back at the numbers above. CodeGraph has no such case: `codegraph init` is a process of
  its own, and ends.

## From no index to the first answer

**Where both named every file, ulsp answered first: 1.8x sooner on Alamofire to 6.7x on Gin and Django.** The
time runs from the `init` command to the answer to one question, asked in a new process. Median of 5 rounds
(fastest to slowest).

| Repository                                                               | Language        | ulsp                      | CodeGraph                    | ulsp faster by |
| ------------------------------------------------------------------------ | --------------- | ------------------------- | ---------------------------- | -------------- |
| [Gin](https://github.com/gin-gonic/gin/tree/27797b155561)                | Go              | 0.54 s (0.52 s to 0.61 s) | 3.62 s (3.54 s to 3.90 s)    | 6.7x           |
| [Alamofire](https://github.com/Alamofire/Alamofire/tree/e2b7fd322870)    | Swift           | 2.85 s (2.18 s to 3.10 s) | 5.21 s (4.70 s to 5.40 s)    | 1.8x           |
| [Excalidraw](https://github.com/excalidraw/excalidraw/tree/c2afe49b0c37) | TypeScript      | 3.72 s (3.52 s to 3.92 s) | 18.70 s (18.14 s to 19.60 s) | 5.0x           |
| [OkHttp](https://github.com/square/okhttp/tree/2fe847b8d81f)             | Kotlin and Java | 2.08 s (1.97 s to 2.33 s) | 11.65 s (11.19 s to 12.12 s) | 5.6x           |
| [Tokio](https://github.com/tokio-rs/tokio/tree/5b726c6fd0b0)             | Rust            | 3.16 s (3.06 s to 3.41 s) | 10.85 s (10.56 s to 11.23 s) | not claimed    |
| [Django](https://github.com/django/django/tree/bb4be85f88aa)             | Python          | 6.31 s (5.84 s to 7.35 s) | 42.44 s (41.42 s to 44.25 s) | 6.7x           |

The question is "what calls this function?". The files that call it are read from the source by a third way,
neither tool's: a text search outside comments and strings.

| Repository | Function              | Files that call it | ulsp names | Proved   | By default | CodeGraph names | Files indexed: ulsp | CodeGraph |
| ---------- | --------------------- | ------------------ | ---------- | -------- | ---------- | --------------- | ------------------- | --------- |
| Gin        | `SetMode`             | 14                 | 14         | 14 of 14 | 14         | 14              | 128                 | 116       |
| Alamofire  | `concurrentlyPerform` | 2                  | 2          | 0 of 2   | 0          | 2               | 490                 | 118       |
| Excalidraw | `vectorFromPoint`     | 15                 | 15         | 15 of 15 | 15         | 15              | 1,098               | 877       |
| OkHttp     | `formatDuration`      | 3                  | 3          | 2 of 3   | 3          | 3               | 767                 | 710       |
| Tokio      | `sleep_until`         | 12                 | 12         | 0 of 12  | 0          | 11 and 1 more   | 883                 | 835       |
| Django     | `get_fixed_timezone`  | 17                 | 17         | 17 of 17 | 17         | 17              | 3,568               | 3,031     |

- **Proved** counts the files where ulsp resolved the use. CodeGraph's list carries no such mark.
- **By default** is what ulsp lists without `--allow-heuristic`: the uses it proved, and those of a name that
  only one declaration has. On Alamofire and Tokio that is nothing.
- **"More"** is a file that names the function without calling it, such as one that exports it again.
- **Tokio:** the call that CodeGraph leaves out (`tokio/tests/async_send_sync.rs`) is written inside a macro,
  so missing it is arguable. No speed is claimed, because its answer is not whole.

## Answers before CodeGraph's first

Both start on Gin with no index. While CodeGraph gets to its first answer, ulsp gives that same answer, opens
one agent's session, and answers one question after another, never two at once.

| Round | CodeGraph's first answer | ulsp's first answer | Answers from ulsp by then |
| ----- | ------------------------ | ------------------- | ------------------------- |
| 1     | 3.53 s                   | 0.63 s              | 518                       |
| 2     | 3.42 s                   | 0.54 s              | 520                       |
| 3     | 3.57 s                   | 0.52 s              | 687                       |
| 4     | 3.35 s                   | 0.53 s              | **579** (the median)      |
| 5     | 3.64 s                   | 0.54 s              | 580                       |

- **The questions** are four kinds in turn, over every function Gin defines exactly once, in alphabetical
  order: where is it, show it, what calls it, what breaks if it changes. No question comes twice.
- **"Nothing calls it" and "0 dependents" count as answers.** 197 of the 579 say so; the other 382 found
  something. 194 of the 197 are about Gin's own tests, benchmarks and examples, which no code calls. A text
  search finds the name nowhere else for 195 of the 197. For the other two (`IsType` and `Number`) ulsp adds
  "+1 uncertain".
- **Not counted:** 8 replies in each round that say several things share the name, and ask which one is meant.
- [All 579 answers](early-answers-gin.tsv), with their times.
- This is one small project, starting from nothing. Once its index is there, CodeGraph answers in milliseconds
  too.

How long one answer took in the median round, once ulsp had its index:

| Question                  | ulsp, median                       |
| ------------------------- | ---------------------------------- |
| Where is it               | 0.9 ms, one in twenty over 3.1 ms  |
| Show it                   | 3.0 ms, one in twenty over 20.3 ms |
| What calls it             | 1.6 ms, one in twenty over 17.4 ms |
| What breaks if it changes | 1.6 ms, one in twenty over 9.8 ms  |

This is Gin alone, the smallest of the six. The [next section](#once-everything-is-indexed) has the times
over all six.

## Once everything is indexed

With all six projects open, 20 functions in each, the same questions to both, three rounds. Median of the
questions that both answered.

| Question            | ulsp                                | CodeGraph                           |
| ------------------- | ----------------------------------- | ----------------------------------- |
| Explore a name      | 23.7 ms, one in twenty over 94.2 ms | 16.0 ms, one in twenty over 41.8 ms |
| Search for a name   | 1.1 ms, one in twenty over 4.1 ms   | 3.3 ms, one in twenty over 10.4 ms  |
| Who calls this name | 5.9 ms, one in twenty over 18.3 ms  | 2.5 ms, one in twenty over 7.4 ms   |

- **Left out:** 12 of the 120 "who calls this name" questions. To 10 of them ulsp says that several things
  share the name and asks which one is meant; for 2, CodeGraph does not know the name.
- **Only the time** was compared here, not what the answers hold: `explore` answers with source code, and the
  two pick different parts of it.

## How it was measured

- **Scripts:** [`codegraph_bench.ts`](../../bench/codegraph_bench.ts) for the first answer,
  [`open_projects_bench.ts`](../../bench/open_projects_bench.ts) for memory and the times once indexed,
  [`early_answers_bench.ts`](../../bench/early_answers_bench.ts) for the answers before CodeGraph's first.
- **Machine:** Intel Haswell virtual machine, 8 cores, Linux 6.8. It was never idle: other work shares it, and
  the load average was 3.3 to 10.5. Neither tool was held to a number of cores, because CodeGraph sizes its
  workers to the machine it finds.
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
- **ulsp:** `npm i -g @developerz.ai/ulsp`, then `ulsp init`. **CodeGraph:** `npm i -g @colbymchenry/codegraph`,
  then `codegraph init --yes`, telemetry off, and its `search` and `callers` tools switched on for agents. Both
  through their npm launchers.
- **Questions** are picked by a rule in the bench, not by hand. For the first answer: of the functions defined
  exactly once, whose name has more than one word and stands for nothing else, the one the most files call, 20
  at most, a plain function before a method. That leaves only 2 or 3 files to find on Alamofire and OkHttp.
  The bench has since learned to read Kotlin's generic functions, so its next run asks OkHttp about
  `immutableListOf`.
- **CodeGraph's native parser** was confirmed to load on this machine, in a run of its own.
- **The race in our video** is Gin: the smallest by files indexed, among those both answered in full
  and where CodeGraph needed at least 2 s.

## Earlier runs, on ulsp 1.2.0

The same day, before 1.3.0 came out. A video or a post that says 422 MB, 1,198 MB or 460 answers shows these.

- **Memory with six projects open:** ulsp 58, 87, 178, 233, 286 and 422 MB; CodeGraph 205, 354, 522, 695, 994
  and 1,198 MB. Both were open at the same time then, so a page they shared was split between them. Right after
  indexing all six itself, ulsp held 773 MB (one round).
- **Answers before CodeGraph's first:** 456, 495, 460, 446 and 462, in 3.43 s to 3.77 s. 138 of the median
  round's 460 found nothing.
- **Two sets of five rounds were thrown away** before those. The first (631, 764, 784, 719, 707) counted
  replies that ask which one is meant. The second (898, 908, 898, 882, 914) counted up to 5.02 s, a
  time CodeGraph had needed when the machine was busier. Since then, each round times CodeGraph itself.
- **Once indexed:** explore 14.3 ms to CodeGraph's 15.7 ms, search 1.1 to 3.3, callers 5.1 to 2.4. Replies that
  ask which one is meant were not left out yet.
- **From no index to the first answer:**
  [as published then](https://github.com/developerz-ai/universal-lsp/blob/7d50df738415bea553014ddebc7dff0eaaa326eb/docs/engine/compared-with-codegraph.md).
  Gin took 0.85 s and 5.02 s, with more other work on the machine.
- **What 1.2.0 missed:** 10 of the 12 files on Tokio, and both files of an earlier question on OkHttp
  (`applyConnectionSpec`). 1.3.0 names all of them; it was asked that OkHttp question again, without a clock.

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
