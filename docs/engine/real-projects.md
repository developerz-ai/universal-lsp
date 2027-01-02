# Tested on real projects

A test of our own says that a rule works where we thought of it. Other people's code is where it
does not. So before a release ulsp is run on large public projects, and its answers are read
against their source. The newest results are [at the end](#results).

## Which layer finds what

| Layer                                                       | Projects                                                    | What it holds ulsp to                                                                 |
| ----------------------------------------------------------- | ----------------------------------------------------------- | ------------------------------------------------------------------------------------- |
| [`bin/qa big`](#run-it-yourself)                            | the large ones, below                                       | no crash, no answer that hangs, each "used at line 9" true, times beside the last one |
| [`bin/qa scip`](qa.md)                                      | seven, below, each with its compiler's own index            | the edges a compiler sees: how many are found, how many that are called certain wrong |
| [`bin/qa smoke`](qa.md)                                     | the pinned corpus, or any directory                         | time, memory and size of the index against [the budgets](performance.md)              |
| [`bin/qa tasks`](evals.md#real-tasks-with-and-without-ulsp) | django, hono, rack: truths taken from their own test suites | whether an agent gets the right answer more often, and for less                       |
| [`bin/qa daemon-soak`](qa.md#the-daemon-soak)               | any clones, for an hour                                     | branch switches, kills, an upgrade with sessions open                                 |

## The projects

Each is fetched at one commit, so a number can be had again. The list, with the question and the
file each run asks about, is [`tests/corpus/big.json`](../../tests/corpus/big.json).

<!-- projects: made of tests/corpus/big.json by scripts/readme.test.ts -->

22 projects:

| Project                                                       | Written in            | Commit         | Asked about                                                                 |
| ------------------------------------------------------------- | --------------------- | -------------- | --------------------------------------------------------------------------- |
| [rails](https://github.com/rails/rails)                       | Ruby                  | `24b33779f469` | `ActiveRecord::Persistence#save`, `ActiveSupport::Notifications.instrument` |
| [django](https://github.com/django/django)                    | Python                | `bb4be85f88aa` | `QuerySet.filter`, `Model.save`                                             |
| [laravel](https://github.com/laravel/framework)               | PHP                   | `140cabc12ca4` | `Illuminate\Container\Container`, `Illuminate\Database\Eloquent\Builder`    |
| [elixir](https://github.com/elixir-lang/elixir)               | Elixir                | `3e5c396f9fba` | `GenServer.call`, `Enum.reduce`                                             |
| [ktor](https://github.com/ktorio/ktor)                        | Kotlin                | `9e23fdd59899` | `HttpClientConfig`, `ApplicationCall`                                       |
| [spring-boot](https://github.com/spring-projects/spring-boot) | Java                  | `f92bec5ab820` | `SpringApplication.run`, `AutoConfigurationImportSelector`                  |
| [aspnetcore](https://github.com/dotnet/aspnetcore)            | C#                    | `62f6ef6d1138` | `WebApplication`, `Microsoft.AspNetCore.Http.HttpContext`                   |
| [kubernetes](https://github.com/kubernetes/kubernetes)        | Go                    | `f8fc52c04da3` | `Scheduler.ScheduleOne`, `Kubelet.SyncPod`                                  |
| [rust-analyzer](https://github.com/rust-lang/rust-analyzer)   | Rust                  | `7a25ec2e3a79` | `AnalysisHost`, `InferenceContext`                                          |
| [godot](https://github.com/godotengine/godot)                 | C++                   | `1d0a6fe97e8e` | `Node::add_child`, `SceneTree`                                              |
| [vscode](https://github.com/microsoft/vscode)                 | TypeScript            | `bec937b61579` | `TextModel.getValueInRange`, `TextModel.getLineContent`                     |
| [bun](https://github.com/oven-sh/bun)                         | Rust, C++, TypeScript | `f4d77acea0ca` | `enqueue_dependency_with_main`, `createInternalModuleRegistry`              |
| [redis](https://github.com/redis/redis)                       | C                     | `a69622cf98a9` | `lookupKeyReadWithFlags`, `processCommand`                                  |
| [neovim](https://github.com/neovim/neovim)                    | C, Lua                | `fcdf812a063b` | `nvim_buf_set_lines`, `lsp.start`                                           |
| [swift-nio](https://github.com/apple/swift-nio)               | Swift                 | `f033a1d06891` | `ByteBuffer.writeInteger`, `EventLoopFuture.whenComplete`                   |
| [flutter](https://github.com/flutter/flutter)                 | Dart                  | `df2f99c347cf` | `RenderObject.markNeedsLayout`, `Navigator.pushNamed`                       |
| [symfony](https://github.com/symfony/symfony)                 | PHP                   | `8acd3be956c0` | `HttpKernel.handle`, `ContainerBuilder.compile`                             |
| [react](https://github.com/facebook/react)                    | JavaScript with Flow  | `599f5cd016e1` | `flushSyncWorkOnAllRoots`, `commitRoot`                                     |
| [tokio](https://github.com/tokio-rs/tokio)                    | Rust                  | `5b726c6fd0b0` | `Runtime::block_on`, `JoinHandle::abort`                                    |
| [spark](https://github.com/apache/spark)                      | Scala                 | `e946d51d6f20` | `DAGScheduler.submitJob`, `TaskSchedulerImpl.resourceOffers`                |
| [home-assistant](https://github.com/home-assistant/core)      | Python                | `7181639c4a69` | `HomeAssistant.async_create_task`, `Entity.async_write_ha_state`            |
| [typescript](https://github.com/microsoft/TypeScript)         | Go, TypeScript        | `89f33179f436` | `Checker.checkSourceFile`, `Checker.getTypeOfExpression`                    |

<!-- /projects -->

They are chosen for what is hard in them: Rails defines methods while it runs, Django and Laravel
reach theirs through strings and containers, Kubernetes has one name in hundreds of packages, Godot
builds classes with macros, ktor has one package in several source sets, React writes its types in Flow,
Spark has Java and Scala in one package, TypeScript keeps 27,000 test programs, most of them wrong on
purpose, beside its compiler, and Bun has 105,000 files.

## Held to a compiler

For seven smaller projects the language's own compiler, or an indexer built on it, writes down what
every name means ([SCIP](https://github.com/sourcegraph/scip)). 2,000 names drawn from each are asked
of ulsp, and every edge that it calls certain is looked up. A release may not fall more than one point
below these ([how they are counted](qa.md)):

<!-- accuracy: made of tests/corpus/scip/baseline.json by scripts/readme.test.ts -->

| Project  | Language        | Certain edges right | References right | References found |
| -------- | --------------- | ------------------- | ---------------- | ---------------- |
| fastapi  | python          | 99.8 %              | 98.7 %           | 97.3 %           |
| ripgrep  | rust            | 99.7 %              | 97.8 %           | 94.2 %           |
| hono     | typescript, tsx | 99.5 %              | 98.3 %           | 98.2 %           |
| rack     | ruby            | 97.9 %              | 98.7 %           | 93.3 %           |
| chi      | go              | 100.0 %             | 99.2 %           | 95.4 %           |
| javapoet | java            | 99.5 %              | 96.7 %           | 95.3 %           |
| fmt      | cpp, c          | 93.3 %              | 97.4 %           | 94.9 %           |

<!-- /accuracy -->

"Certain edges right" is the number to look at first: it is what an answer states without a mark. The
others count every guess that is shown as one. fmt is macros and templates, the hardest there is
for a program that does not compile the code.

### TypeScript's own checker

The sample above has one TypeScript project. For 1.5 TypeScript's checker was asked about every use of
a name in four, parameters and local variables apart (2026-12-28, 1.4.0 beside the TypeScript changes of
1.5 alone). A certain answer is right where the checker names the same definition, and wrong where it
names another, of the project or of a library:

| Project                        | Commit         | Uses of its own definitions | Certain and right, 1.4.0 → 1.5 | Certain and wrong |
| ------------------------------ | -------------- | --------------------------: | -----------------------------: | ----------------: |
| hono                           | `4eb101dd03e6` |                      18,026 |                12,263 → 12,311 |           28 → 26 |
| zod                            | `b500a2ee9513` |                      60,966 |                24,829 → 34,949 |           48 → 73 |
| excalidraw                     | `c2afe49b0c37` |                     128,218 |                68,707 → 78,559 |           49 → 49 |
| vscode: base, platform, editor | `bec937b61579` |                   1,299,108 |              958,954 → 961,166 |     1,517 → 1,116 |

No use that was certain and right in 1.4.0 is lost. Of zod's 25 new wrong ones 24 name the method that a
constant holds and not the interface's of the same name.

**Not in the table** are the certain answers that the checker does not judge, in 1.5: it has no answer or
did not load the package they come from (zod 721, vscode 351, excalidraw 13); it names the file, for the
`z` of `z.ZodType` (zod 384, vscode 733, hono and excalidraw 2 each); or it takes the key of an object
literal for a definition of its own (excalidraw 326, vscode 117, hono 8, zod 1). No packages were
installed for hono, zod and vscode. At least 192 of vscode's 351 are wrong too. The larger causes are in
[known-limits.md](../analysis/known-limits.md#typescript-certain-and-wrong). The script that asked is not
in the repository.

## Run it yourself

```bash
bin/dev build                              # or set ULSP_BIN to any ulsp
bin/qa big django                          # one project
bin/qa big                                 # all of them: 5 GB of clones, about an hour
bin/qa big django --against 1.7.0          # an older release beside it, or a binary
```

A run indexes the project from nothing, with a cache of its own, and then asks `status`, `sync`,
`map`, `relations`, `impact`, `affected`, `explore` and `search`, each in a new process: a time is that
of a first question, the slowest there is. It fails on a crash, an internal error, an answer that
takes 90 seconds, or a symbol of the list that is not found. Every answer is kept in `tmp/qa/<date>/big/`.

`places right` is checked against the code: for each line on which `relations` says that a proven user
uses a symbol, the symbol's name has to stand on that line. A constructor called by its type's name,
or an import under another name, counts as wrong there, so 100 % is not the aim. A lower number than
the last release's is a defect until it is explained.

`files with fewer symbols` needs `--against`: a total hides a loss, for a project can gain 10,000
symbols while one header loses all of its own. `lost.txt` beside the answers has each such file, and
the lines that had a symbol and have none now. Fewer is right where the older one was wrong (a C++
object `Lock lock(mutex);` taken for a function), so each file is read before a release, not counted.

Take the times on a machine that does nothing else, and of binaries made the same way: what is
published comes of `docker build -f docker/release.Dockerfile -o out .`.

Nothing is written to a clone, and no project's own code is run. To try ulsp on a repository of
yours, `ulsp init` in it is all: [what an index costs](performance.md).

## How an answer is judged

The numbers say that something changed, not that it is right. So for each project somebody reads
the answers, an agent does most of it, and asks of each:

1. **Is what it calls certain true?** The line is opened. One wrong certain edge is worse than ten
   missing ones, for nobody checks it.
2. **What does it not say?** `grep` for the name shows the uses that are neither listed nor counted as
   unexplained. Each is a defect, or a line in [known-limits.md](../analysis/known-limits.md).
3. **Would it have saved the reader work?** An answer that is right and useless is a defect too.

What is wrong becomes a small test with invented names, in our suite, before the fix. The project's
own code never does.

A finding in a private repository is reported by its shape (`a constant under two gems' modules`), never
by a name, a path or a line of it.

## Results

1.3 beside 1.2.0, 2026-12-26, on 8 cores, each a release binary. One number: the same in both, or 1.2.0
had none.

| Project        |  Files |           Symbols |     First index |   Memory for it |     What nothing refers to | A first `explore` |
| -------------- | -----: | ----------------: | --------------: | --------------: | -------------------------: | ----------------: |
| rails          |  4,632 |   82,089 → 92,308 | 24.6 s → 12.9 s |   336 → 393 MiB |             10.4 s → 6.0 s |   250 ms → 390 ms |
| django         |  3,568 |            68,228 |   5.9 s → 4.4 s |   262 → 281 MiB |              7.2 s → 1.9 s |   450 ms → 940 ms |
| laravel        |  3,405 |            50,379 |           4.2 s |   257 → 234 MiB |              1.8 s → 1.6 s |   100 ms → 260 ms |
| elixir         |    711 |   21,682 → 29,568 |   1.8 s → 1.7 s |   120 → 125 MiB |              2.2 s → 1.7 s |   180 ms → 400 ms |
| ktor           |  2,797 |            40,665 |   3.8 s → 4.2 s |   212 → 204 MiB |              1.8 s → 1.4 s |   250 ms → 160 ms |
| spring-boot    |  9,774 |           103,301 |   7.9 s → 7.0 s |   453 → 442 MiB |              3.6 s → 2.0 s |   580 ms → 740 ms |
| aspnetcore     | 14,447 | 400,154 → 400,783 | 24.6 s → 26.6 s | 1093 → 1093 MiB |            21.7 s → 16.7 s |   560 ms → 860 ms |
| kubernetes     | 21,314 | 788,288 → 789,096 | 26.9 s → 27.1 s | 1417 → 1425 MiB |              5.3 s → 1.7 s |   760 ms → 690 ms |
| rust-analyzer  |  1,737 |            46,411 |   crash → 6.0 s |         287 MiB |                      3.2 s |            250 ms |
| godot          |  5,686 | 222,823 → 222,685 | 26.7 s → 24.3 s |   836 → 816 MiB |            60.0 s → 19.5 s |    890 ms → 1.8 s |
| vscode         | 19,823 | 880,654 → 966,417 | 51.8 s → 63.1 s | 2020 → 2448 MiB | no answer in 90 s → 61.8 s |     1.2 s → 1.5 s |
| bun            | 89,007 |           901,165 | crash → 118.3 s |        3012 MiB |                     53.1 s |             1.5 s |
| redis          |  1,599 |   56,328 → 58,406 |   3.7 s → 3.1 s |   249 → 272 MiB |              2.6 s → 2.4 s |   140 ms → 300 ms |
| neovim         |  1,500 |   31,172 → 39,419 |           4.0 s |   251 → 263 MiB |              4.6 s → 5.1 s |   190 ms → 780 ms |
| swift-nio      |    769 |            21,975 |   2.9 s → 2.0 s |   160 → 164 MiB |              1.4 s → 1.3 s |   310 ms → 730 ms |
| flutter        | 12,286 | 250,892 → 304,399 | 21.7 s → 23.9 s |   733 → 839 MiB | no answer in 90 s → 37.3 s |   580 ms → 620 ms |
| symfony        | 13,681 |           144,819 | 10.7 s → 10.6 s |   601 → 547 MiB |             11.9 s → 5.0 s |    660 ms → 1.0 s |
| react          |  7,103 |   65,169 → 87,823 |   6.8 s → 6.1 s |   278 → 322 MiB |             10.5 s → 6.5 s |   240 ms → 350 ms |
| tokio          |    883 |   14,976 → 16,261 |   2.0 s → 2.5 s |   128 → 138 MiB |            970 ms → 310 ms |   190 ms → 160 ms |
| spark          | 11,982 | 290,657 → 328,179 | 19.9 s → 23.6 s |   809 → 979 MiB | no answer in 90 s → 35.0 s |    800 ms → 1.5 s |
| home-assistant | 29,140 | 870,218 → 870,219 | 41.0 s → 35.6 s | 1683 → 1736 MiB | no answer in 90 s → 37.5 s |     1.0 s → 1.2 s |
| typescript     | 34,389 | 337,958 → 410,263 | 24.2 s → 21.3 s |  997 → 1055 MiB |             16.5 s → 9.1 s |    850 ms → 1.4 s |

1.3 answered every question on all 22. 1.2.0 crashed on two, had no answer in time on four, and on two
could not say about the names it was asked. Of the 10,561 places that `relations` called proven, the name stood on
each line. The other commands take about as long as they did.

**A first `explore` is slower**, in the middle 0.7 seconds where it was 0.5: it reads more of the files to
put the right one first. So is `affected` on vscode (13.7 seconds, 7.5 before) and spark (2.0, 1.0 before).
Since then django is back at the time of 1.2.0 and others are part of the way
([performance.md](performance.md#measured-a-first-explore-2026-12-27)).

**What nothing refers to** is searched for on all cores in 1.4: on one runner VS Code went from 50 to 19
seconds, Spark from 32 to 15 ([what took the time](performance.md#measured-all-that-nothing-uses-in-a-large-repository-2026-12-27)).

What the runs found was fixed in 1.3 itself, each with a test made from the place that showed it:

| Where                                  | What was wrong                                                                                | Now                                                |
| -------------------------------------- | --------------------------------------------------------------------------------------------- | -------------------------------------------------- |
| rust-analyzer, bun                     | 1.2.0 ends with a crash while it indexes                                                      | indexed, bun with its 89,007 files                 |
| rails                                  | what a test class may be built on was worked out again for each file                          | half the time to index                             |
| rails                                  | three of four constant paths in its tests had no edge                                         | certain where no class of the project has the name |
| vscode, flutter, spark, home-assistant | what nothing refers to: no answer in 90 s                                                     | 35 to 62 s                                         |
| react                                  | files with the types of Flow lost half their functions                                        | read with the TSX grammar                          |
| typescript, vscode                     | files over 1 MiB had no symbols, TypeScript's checker among them, and nothing said so         | read up to 4 MiB                                   |
| django                                 | a proven row named lines that use another class (`User.objects` beside `ContentType.objects`) | the lines that prove it                            |
| godot, flutter, aspnetcore             | a C++ object that takes arguments (`Lock lock(mutex);`) was listed as a function              | an object                                          |

**What 1.3 finds less of** was looked through in each project where a file has fewer symbols. Nearly all
of it is C++ objects and calls that 1.2.0 took for functions. The rest are C++ operators and
destructors written in their class, which are definitions again after 1.3.0, and a known limit,
[JavaScript with Flow types that TypeScript does not have](../analysis/known-limits.md#what-has-no-edge),
which TypeScript's own tests for wrong programs look like too.
