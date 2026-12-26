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
| fastapi  | python          | 99.8 %              | 99.5 %           | 87.4 %           |
| ripgrep  | rust            | 99.7 %              | 97.7 %           | 94.1 %           |
| hono     | typescript, tsx | 99.8 %              | 85.8 %           | 75.4 %           |
| rack     | ruby            | 97.9 %              | 98.7 %           | 93.3 %           |
| chi      | go              | 100.0 %             | 99.2 %           | 95.4 %           |
| javapoet | java            | 99.5 %              | 96.6 %           | 95.2 %           |
| fmt      | cpp, c          | 93.3 %              | 97.4 %           | 94.9 %           |

<!-- /accuracy -->

"Certain edges right" is the number to look at first: it is what an answer states without a mark. The
others count every guess that is shown as one. fmt is macros and templates, the hardest there is
for a program that does not compile the code.

## Run it yourself

```bash
bin/dev build                              # or set ULSP_BIN to any ulsp
bin/qa big django                          # one project
bin/qa big                                 # all of them: 5 GB of clones, about an hour
bin/qa big django --against ~/old/ulsp     # an older binary beside it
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
