# Tested on real projects

A test of our own says that a rule works where we thought of it. Other people's code is where it
does not. So before a release ulsp is run on large public projects, and its answers are read
against their source. The newest results are [at the end](#results).

## Which layer finds what

| Layer                                                       | Projects                                                    | What it holds ulsp to                                                                 |
| ----------------------------------------------------------- | ----------------------------------------------------------- | ------------------------------------------------------------------------------------- |
| [`bin/qa big`](#run-it-yourself)                            | twelve large ones, below                                    | no crash, no answer that hangs, each "used at line 9" true, times beside the last one |
| [`bin/qa scip`](qa.md)                                      | seven, below, each with its compiler's own index            | the edges a compiler sees: how many are found, how many that are called certain wrong |
| [`bin/qa smoke`](qa.md)                                     | the pinned corpus, or any directory                         | time, memory and size of the index against [the budgets](performance.md)              |
| [`bin/qa tasks`](evals.md#real-tasks-with-and-without-ulsp) | django, hono, rack: truths taken from their own test suites | whether an agent gets the right answer more often, and for less                       |
| [`bin/qa daemon-soak`](qa.md#the-daemon-soak)               | any clones, for an hour                                     | branch switches, kills, an upgrade with sessions open                                 |

## The twelve

Each is fetched at one commit, so a number can be had again. The list, with the question and the
file each run asks about, is [`tests/corpus/big.json`](../../tests/corpus/big.json).

| Project       | Written in           | Commit         | Asked about                                                                 |
| ------------- | -------------------- | -------------- | --------------------------------------------------------------------------- |
| rails         | Ruby                 | `24b33779f469` | `ActiveRecord::Persistence#save`, `ActiveSupport::Notifications.instrument` |
| django        | Python               | `bb4be85f88aa` | `QuerySet.filter`, `Model.save`                                             |
| laravel       | PHP                  | `140cabc12ca4` | `Illuminate\Container\Container`, `Builder`                                 |
| elixir        | Elixir               | `3e5c396f9fba` | `GenServer.call`, `Enum.reduce`                                             |
| ktor          | Kotlin               | `9e23fdd59899` | `HttpClient`, `ApplicationCall`                                             |
| spring-boot   | Java                 | `f92bec5ab820` | `SpringApplication.run`, `AutoConfigurationImportSelector`                  |
| aspnetcore    | C#                   | `62f6ef6d1138` | `WebApplication`, `HttpContext`                                             |
| kubernetes    | Go                   | `f8fc52c04da3` | `Scheduler.scheduleOne`, `Kubelet.syncPod`                                  |
| rust-analyzer | Rust                 | `7a25ec2e3a79` | `Analysis`, `InferenceContext`                                              |
| godot         | C++                  | `1d0a6fe97e8e` | `Node::add_child`, `SceneTree`                                              |
| vscode        | TypeScript           | `bec937b61579` | `InstantiationService`, `TextModel`                                         |
| bun           | C++, Zig, TypeScript | `f4d77acea0ca` | `Lockfile`, `WebCore::Blob`                                                 |

They are chosen for what is hard in them: Rails defines methods while it runs, Django and Laravel
reach theirs through strings and containers, Kubernetes has one name in hundreds of packages, Godot
builds classes with macros, ktor has one package in several source sets, Bun has 105,000 files.

## Held to a compiler

For seven smaller projects the language's own compiler, or an indexer built on it, writes down what
every name means ([SCIP](https://github.com/sourcegraph/scip)). 2,000 names drawn from each are asked
of ulsp, and every edge that it calls certain is looked up. A release may not fall more than one point
below these ([how they are counted](qa.md)):

<!-- accuracy: made of tests/corpus/scip/baseline.json by scripts/readme.test.ts -->

| Project  | Language        | Certain edges right | References right | References found |
| -------- | --------------- | ------------------- | ---------------- | ---------------- |
| fastapi  | python          | 99.7 %              | 99.5 %           | 87.4 %           |
| ripgrep  | rust            | 99.7 %              | 97.7 %           | 94.1 %           |
| hono     | typescript, tsx | 99.8 %              | 81.4 %           | 71.5 %           |
| rack     | ruby            | 97.9 %              | 98.7 %           | 92.5 %           |
| chi      | go              | 100.0 %             | 99.2 %           | 95.4 %           |
| javapoet | java            | 99.4 %              | 96.6 %           | 95.2 %           |
| fmt      | cpp, c          | 93.1 %              | 77.5 %           | 75.5 %           |

<!-- /accuracy -->

"Certain edges right" is the number to look at first: it is what an answer states without a mark. The
others count every guess that is shown as one. fmt is macros and templates, the hardest there is
for a program that does not compile the code.

## Run it yourself

```bash
bin/dev build                              # or set ULSP_BIN to any ulsp
bin/qa big django                          # one project
bin/qa big                                 # all twelve: 3.3 GB of clones, about half an hour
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
