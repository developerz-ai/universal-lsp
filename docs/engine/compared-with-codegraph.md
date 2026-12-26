# Compared with CodeGraph

From no index at all to the first answer: ulsp 1.2.0 and
[CodeGraph](https://github.com/colbymchenry/codegraph) 1.6.7, on six of the seven repositories CodeGraph's own README
measures itself on. Measured 2026-12-26 with [`bench/codegraph_bench.ts`](../../bench/codegraph_bench.ts).

**Where both named every file, ulsp answered first: 1.5x sooner on Alamofire to 6.9x on Django.**
Those are Gin, Alamofire, Excalidraw and Django. On OkHttp and Tokio ulsp was also sooner, but it
left files out of an answer, so no speed is claimed there:

- **Kotlin and Java:** OkHttp was asked two questions ([why](#how-it-was-measured)). On the first
  CodeGraph named 2 of 2 files and ulsp 0. On the second both named 3 of 3.
- **Rust:** on Tokio CodeGraph named 11 of 12 files and ulsp 2.
- ulsp named more files than CodeGraph on none of the six.
- **By default ulsp shows less.** It leaves out the uses it only guessed and says how many there are.
  `--allow-heuristic` lists those too, and was on here. Without it, it lists 0 files on Alamofire and
  0 files on Tokio.

This is about the first index and the first answer only.

## Times

Median of 5 rounds (fastest to slowest). Lower is better.

| Repository                                                                    | Language        | ulsp                      | CodeGraph                    | ulsp faster by |
| ----------------------------------------------------------------------------- | --------------- | ------------------------- | ---------------------------- | -------------- |
| [Gin](https://github.com/gin-gonic/gin/tree/27797b155561)                     | Go              | 0.85 s (0.67 s to 0.96 s) | 5.02 s (4.91 s to 5.68 s)    | 5.9x           |
| [Alamofire](https://github.com/Alamofire/Alamofire/tree/e2b7fd322870)         | Swift           | 5.41 s (5.36 s to 5.93 s) | 8.04 s (7.43 s to 9.01 s)    | 1.5x           |
| [Excalidraw](https://github.com/excalidraw/excalidraw/tree/c2afe49b0c37)      | TypeScript      | 4.03 s (3.57 s to 5.55 s) | 21.17 s (19.73 s to 29.43 s) | 5.3x           |
| [OkHttp](https://github.com/square/okhttp/tree/2fe847b8d81f), first question  | Kotlin and Java | 2.27 s (2.23 s to 2.40 s) | 12.50 s (11.66 s to 13.66 s) | not claimed    |
| [OkHttp](https://github.com/square/okhttp/tree/2fe847b8d81f), second question | Kotlin and Java | 2.11 s (1.98 s to 2.27 s) | 12.39 s (11.75 s to 13.26 s) | not claimed    |
| [Tokio](https://github.com/tokio-rs/tokio/tree/5b726c6fd0b0)                  | Rust            | 2.84 s (2.70 s to 3.04 s) | 10.99 s (10.51 s to 11.46 s) | not claimed    |
| [Django](https://github.com/django/django/tree/bb4be85f88aa)                  | Python          | 6.19 s (6.01 s to 6.61 s) | 42.80 s (41.16 s to 45.06 s) | 6.9x           |

The time runs from the `init` command to the answer to one question, asked in a new process.

## What each one indexed and answered

The question is "what calls this function?". The files that call it are read from the source by a
third way, neither tool's: a text search outside comments and strings.

| Repository | Function              | Files that call it | ulsp names | Proved   | By default | CodeGraph names | Files indexed: ulsp | CodeGraph |
| ---------- | --------------------- | ------------------ | ---------- | -------- | ---------- | --------------- | ------------------- | --------- |
| Gin        | `SetMode`             | 14                 | 14         | 14 of 14 | 14         | 14              | 128                 | 116       |
| Alamofire  | `concurrentlyPerform` | 2                  | 2          | 0 of 2   | 0          | 2               | 490                 | 118       |
| Excalidraw | `vectorFromPoint`     | 15                 | 15         | 15 of 15 | 15         | 15              | 1,098               | 877       |
| OkHttp     | `applyConnectionSpec` | 2                  | 0          | 0 of 0   | 0          | 2               | 767                 | 710       |
| OkHttp     | `formatDuration`      | 3                  | 3          | 2 of 3   | 3          | 3               | 767                 | 710       |
| Tokio      | `sleep_until`         | 12                 | 2          | 0 of 2   | 0          | 11 and 1 more   | 883                 | 835       |
| Django     | `get_fixed_timezone`  | 17                 | 17         | 17 of 17 | 17         | 17              | 3,568               | 3,031     |

- **Proved** counts the files where ulsp resolved the use. CodeGraph's list carries no such mark.
- **By default** is what ulsp lists without `--allow-heuristic`: the uses it proved, and those of a name that
  only one declaration has.
- **"More"** is a file that names the function without calling it, such as one that exports it again.
- In Tokio, one of the 12 calls (`tokio/tests/async_send_sync.rs`) is written inside a macro, so
  missing it is arguable.
- ulsp also indexes file kinds that CodeGraph leaves out, so it did not win by reading less. It
  does miss links in Kotlin and Rust, and some of the time saved may be that.

## How it was measured

- **Machine:** Intel Haswell virtual machine, 8 cores, Linux 6.8. It was never idle: other work shares it, and
  the load average was 6.1 to 15.6. Neither tool was held to a number of cores, because CodeGraph sizes its
  workers to the machine it finds.
- **Each run** gets a fresh copy of the repository, a home directory of its own and no process left
  from the run before. The tools run one at a time, and the other one goes first every round.
- **An index that is not finished gains nothing:** the clock stops at the answer, and a run is refused
  when an index reports a failure or the same question gets another answer half a second later. Every
  round has to give the same answer as the first.
- **ulsp:** `npm i -g @developerz.ai/ulsp`, then `ulsp init`. **CodeGraph:** `npm i -g @colbymchenry/codegraph`,
  then `codegraph init --yes`, telemetry off. Both through their npm launchers.
- **Questions** are picked by a rule in the bench, not by hand. Of the functions defined exactly once,
  whose name has more than one word and stands for nothing else: the one the most files call, 20 at
  most, a plain function before a method. That leaves only 2 or 3 files to find on Alamofire and OkHttp.
- **What came before:** trial runs, which changed that rule until a text search could settle the
  question, and one full run that was thrown away, because the text search had missed five files in
  Excalidraw. The times on the other five repositories came out the same way in it.
- **OkHttp's two questions:** the text search first skipped code inside strings, such as Kotlin's
  `"${f()}"`. Now it reads that, and the rule picks `formatDuration` instead of `applyConnectionSpec`, so
  OkHttp was run again the same day. Both runs are shown. The rule's new pick would put OkHttp at 5.9x, but
  ulsp's miss on the first question is just as real, so no speed is claimed. The other five
  questions and their files stay the same.
- **CodeGraph's native parser** was confirmed to load on this machine, in a run of its own.
- **The race in our video** is Gin: the smallest by files indexed, among those both answered in full
  and where CodeGraph needed at least 2 s. Its 5.9x is above the middle of the four.

## What this does not show

- **Every day after the first.** Both keep their index and take in only what changed. That is most of the
  time anyone spends with either, and it was not measured here.
- **VS Code,** the seventh and largest repository in CodeGraph's table. It was left out for its running
  time.
- **How well an agent works with either.** CodeGraph publishes such a benchmark in its README.
- One or two questions for each repository are a check that the index works, not a measure of quality.

## Run it yourself

```bash
# X.Y.Z: the versions at the top of this page
npm i -g @developerz.ai/ulsp@X.Y.Z @colbymchenry/codegraph@X.Y.Z
git clone https://github.com/gin-gonic/gin checkouts/gin   # and the others above, at their commits
bun run bench/codegraph_bench.ts checkouts --repos gin --ulsp "$(which ulsp)" --codegraph "$(which codegraph)"
```

Something wrong or unfair here? [Open an issue](https://github.com/developerz-ai/universal-lsp/issues) and it gets corrected on this page.
