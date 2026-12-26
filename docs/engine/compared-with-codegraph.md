# Compared with CodeGraph

From no index at all to the first answer: ulsp 1.2.0 and
[CodeGraph](https://github.com/colbymchenry/codegraph) 1.6.7, on six of the seven repositories CodeGraph's own README
measures itself on. Measured 2026-12-26 with [`bench/codegraph_bench.ts`](../../bench/codegraph_bench.ts).

**ulsp answered first on all six, by 1.4x (Alamofire) to 7.0x (Django).** This is about the first
index only. It says nothing about which answers are better, and there CodeGraph is ahead in places:

- **Kotlin and Java:** on OkHttp CodeGraph named 2 of 2 files and ulsp 0.
- **Rust:** on Tokio CodeGraph named 11 of 12 files and ulsp 2.
- **By default ulsp shows less.** It lists the uses it proved and says how many it is unsure of;
  `--allow-heuristic` lists those too, and was on here.

On Gin, Alamofire, Excalidraw and Django both named the same number of files.

## Times

Median of 5 rounds (fastest to slowest). Lower is better.

| Repository                                                               | Language        | ulsp                      | CodeGraph                    | ulsp faster by |
| ------------------------------------------------------------------------ | --------------- | ------------------------- | ---------------------------- | -------------- |
| [Gin](https://github.com/gin-gonic/gin/tree/27797b155561)                | Go              | 0.53 s (0.51 s to 0.67 s) | 3.52 s (3.35 s to 3.86 s)    | 6.7x           |
| [Alamofire](https://github.com/Alamofire/Alamofire/tree/e2b7fd322870)    | Swift           | 3.54 s (3.44 s to 3.76 s) | 4.95 s (4.77 s to 5.08 s)    | 1.4x           |
| [Excalidraw](https://github.com/excalidraw/excalidraw/tree/c2afe49b0c37) | TypeScript      | 3.49 s (3.34 s to 3.90 s) | 18.72 s (17.89 s to 19.59 s) | 5.4x           |
| [OkHttp](https://github.com/square/okhttp/tree/2fe847b8d81f)             | Kotlin and Java | 2.08 s (2.06 s to 2.25 s) | 11.54 s (11.47 s to 12.28 s) | 5.6x           |
| [Tokio](https://github.com/tokio-rs/tokio/tree/5b726c6fd0b0)             | Rust            | 2.87 s (2.78 s to 3.16 s) | 10.95 s (10.85 s to 11.51 s) | 3.8x           |
| [Django](https://github.com/django/django/tree/bb4be85f88aa)             | Python          | 6.28 s (5.89 s to 6.37 s) | 43.68 s (41.67 s to 44.85 s) | 7.0x           |

The time runs from the `init` command to the answer to one question, asked in a new process.

## What each one indexed and answered

The question is "what calls this function?". The files that call it are read from the source by a
third way, neither tool's: a text search outside comments and strings.

| Repository | Function              | Files that call it | ulsp names    | Proved   | CodeGraph names | Files indexed: ulsp | CodeGraph |
| ---------- | --------------------- | ------------------ | ------------- | -------- | --------------- | ------------------- | --------- |
| Gin        | `SetMode`             | 14                 | 14            | 14 of 14 | 14              | 128                 | 116       |
| Alamofire  | `concurrentlyPerform` | 2                  | 2             | 0 of 2   | 2               | 490                 | 118       |
| Excalidraw | `pointDistance`       | 19                 | 19 and 5 more | 24 of 24 | 19 and 5 more   | 1,098               | 877       |
| OkHttp     | `applyConnectionSpec` | 2                  | 0             | 0 of 0   | 2               | 767                 | 710       |
| Tokio      | `sleep_until`         | 12                 | 2             | 0 of 2   | 11 and 1 more   | 883                 | 835       |
| Django     | `get_fixed_timezone`  | 17                 | 17            | 17 of 17 | 17              | 3,568               | 3,031     |

- **Proved** counts the files where ulsp resolved the use. CodeGraph's list carries no such mark.
- **"More"** are files the text search does not count: some import the function without calling it.
- ulsp also indexes file kinds that CodeGraph leaves out, so it did not win by reading less.

## How it was measured

- **Machine:** Intel Haswell virtual machine, 8 cores, Linux 6.8, shared with other work: the load
  average was 5.3 to 9.9. Neither tool was held to a number of cores, because CodeGraph sizes its
  workers to the machine it finds.
- **Each run** gets a fresh copy of the repository, a home directory of its own and no process left
  from the run before. The tools run one at a time, and the other one goes first every round.
- **An index that is not finished gains nothing:** the clock stops at the answer, and a run is refused
  when an index reports a failure or the same question gets another answer half a second later.
- **ulsp:** `npm i -g @developerz.ai/ulsp`, then `ulsp init`. **CodeGraph:** `npm i -g @colbymchenry/codegraph`,
  then `codegraph init --yes`, telemetry off. Both through their npm launchers.
- **Questions** are picked by a rule in the bench, not by hand: the function defined once that the
  most files call, 20 at most. Trial runs came first and changed that rule until a text search could
  settle the question; it was committed before the runs above.

## What this does not show

- **Every day after the first.** Both keep their index and take in only what changed. That is most of the
  time anyone spends with either, and it was not measured here.
- **VS Code,** the seventh and largest repository in CodeGraph's table. It was left out for its running
  time.
- **How well an agent works with either.** CodeGraph publishes such a benchmark in its README.
- One question for each repository is a check that the index works, not a measure of quality.

## Run it yourself

```bash
npm i -g @developerz.ai/ulsp@1.2.0 @colbymchenry/codegraph@1.6.7
git clone https://github.com/gin-gonic/gin checkouts/gin   # and the others above, at their commits
bun run bench/codegraph_bench.ts checkouts --repos gin --ulsp "$(which ulsp)" --codegraph "$(which codegraph)"
```

Something wrong or unfair here? [Open an issue](https://github.com/developerz-ai/universal-lsp/issues) and it gets corrected on this page.
