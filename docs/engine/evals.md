# Agent evals (offline)

Does one ulsp call replace the grep-and-read loop an agent runs without it? Measured
without a model, so a run is free, reproducible and offline:
`bun run bench/evals/run.ts` (harness: `bench/evals/run.ts`, pure logic and its tests:
`scripts/qa/evals/offline.ts`). The model-in-the-loop evals — real `claude -p` sessions,
MCP adoption rate, judged answers — are `bin/qa evals` ([qa.md](qa.md)); they cost money
and are not reproducible, so they are a periodic check, not this table. Whether an agent
gets a task done better with ulsp than without is `bin/qa tasks`,
[below](#real-tasks-with-and-without-ulsp).

## Method

Each task is a question an agent asks before editing — where is X defined, who calls
it, where does this behaviour live — with the facts a correct answer must contain
verbatim: repo-relative paths and definition lines. Task sets live in
`bench/evals/tasks/`: `self.json` asks about this repo; `ripgrep.json`, `chi.json`,
`javapoet.json` and `fmt.json` about public Rust, Go, Java and C++ ones; `tokio.json`,
`alamofire.json`, `sidekiq.json` and `zod.json` about a Rust, a Swift, a Ruby and a TypeScript
one, each question written from the sources before any answer to it was seen, so that they say
how it does where nobody tuned it. Such a set names
its repo as `name@commit`, the corpus pin it was written against (`bin/qa corpus fetch
<name>`), and a corpus pinned elsewhere is refused: its facts would not hold. A set that quotes private code (the dz
monorepo) is kept out of this public tree and passed with `--tasks <file> --repo <dir>`;
only its aggregate numbers are published here.

| Arm         | What it does                                                                                                                                                                                                   |
| ----------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `grep-read` | One Grep (`rg --count`, listed as Claude Code's default `files_with_matches`), then one Read per file for the 5 files with the most matches (`--read-files`), as Read returns them: first 2000 lines, numbered |
| `ulsp`      | One `ulsp explore <query>`: the MCP `explore` answer                                                                                                                                                           |
| `codegraph` | One `codegraph explore <query>` (`--codegraph`; runs a third-party binary, so it is opt-in)                                                                                                                    |

- **Answered**: every expected fact appears in what the arm returned.
- **Tokens**: `ceil(bytes / 3.6)` of everything the agent would read (docs/engine/mcp.md).
- **Calls**: tool calls the strategy made. **Wall**: the arm's own time (no model time).
- **Hook**: `ulsp hook pre-tool-use` (packaging/agents) timed on each task's Grep pattern,
  5 runs per task; "hint" is how many Greps it annotated.

The target is copied (tracked files only) into a scratch directory and indexed there
with a scratch `XDG_CACHE_HOME`; nothing is written into the measured repository.
The grep-read arm is deliberately simple: a real agent may read fewer files (fewer
tokens, more misses) or narrow its regex after a first look (more calls). It is the
honest baseline the plan asks for (research.md, "grep+read agent baseline"), stated
next to every number.

## Results

2026-12-08, clang -O2 `release` preset, codegraph 1.6.7. Box: 16 cores, shared (load
average 8–17 during the runs), so wall times are a trend, not a claim; tokens, calls and
answers do not depend on load. The answer key (`bench/evals/`, this file, any in-repo
`--tasks` file) is deleted from the scratch copy before any arm runs, and
`offline.test.ts` fails when a fact of the self set stops being true of the tree.
"Before" is main after #92; "after" is the branch that fixed what the misses below
named (C++ nested namespaces, re-exports through barrels, the focused `explore`, the
hook's symbol-table read).

**self** — this repo, 3241 files, 12 tasks. `ulsp init` 1.5 s, `codegraph init` 30.6 s.

| arm              | answered | calls / task | tokens / task (median) | tokens / answer | wall / task (median) |
| ---------------- | -------- | ------------ | ---------------------- | --------------- | -------------------- |
| grep-read        | 12/12    | 5            | 7747                   | 7667            | 25 ms                |
| ulsp (before)    | 10/12    | 1            | 3831                   | 4711            | 31 ms                |
| **ulsp (after)** | 12/12    | 1            | 1324                   | 1595            | 40 ms                |
| codegraph        | 11/12    | 1            | 955                    | 2293            | 378 ms               |

Hook: before p50 25 ms, p99 29 ms; after p50 3 ms, p99 29 ms (one outlier under load),
a hint on 12/12 Greps.

**dz** — the developerz.ai monorepo (TypeScript), 23972 files, 9 tasks (task set out of
tree). `ulsp init` 21 s. codegraph not run (its init took 598 s on this repo, research.md).

| arm              | answered | calls / task | tokens / task (median) | tokens / answer | wall / task (median) |
| ---------------- | -------- | ------------ | ---------------------- | --------------- | -------------------- |
| grep-read        | 8/9      | 5.44         | 27556                  | 37177           | 38 ms                |
| ulsp (before)    | 7/9      | 1            | 2868                   | 4102            | 410 ms               |
| **ulsp (after)** | 8/9      | 1            | 579                    | 877             | 381 ms               |

Hook: before p50 354 ms, p99 370 ms (over the 300 ms target: it decoded every file's
facts); after p50 11 ms, p99 15 ms. It now maps the checkpoint's symbol-table columns,
verifies their chunks and scans the name column — no facts, records or graph
(`engine/src/cli/verbs_hook.cpp`, pinned by `CliHook.AnswersFromTheSymbolTableAlone…`,
which deletes the facts and graph files first).

### Questions in words, four more repositories (2026-12-22)

Eight questions each, most in words ("how is the display width of a string computed").
"Before" is a `release` build of the commit this work started from (`ef769846`, version
0.7.0, not the published archive); "after" is a `dev` build that ranks a question by how
much of it a definition answers ([mcp.md](mcp.md)). The presets differ in
speed and the load average was 30, so no wall times.

| set      | grep-read | ulsp (before) | ulsp (after) | tokens / task, grep-read | before | after |
| -------- | --------- | ------------- | ------------ | ------------------------ | ------ | ----- |
| self     | 11/12     | 12/12         | 12/12        | 10641                    | 1420   | 1569  |
| ripgrep  | 5/8       | 3/8           | 4/8          | 63114                    | 1982   | 2129  |
| chi      | 8/8       | 4/8           | 7/8          | 13396                    | 1914   | 1335  |
| javapoet | 8/8       | 4/8           | 7/8          | 22233                    | 3102   | 2134  |
| fmt      | 8/8       | 2/8           | 6/8          | 86351                    | 1802   | 2671  |
| **all**  | 40/44     | 25/44         | 36/44        |                          |        |       |

Before, a word of the question won by being somebody's name: a YAML key, or a class half
the code uses. The self set's "before" counts one task whose expected file had moved since.
What is still missed asks in words the code does not use: "arguments read from the config
file" is `args`, "how are strings escaped" is answered beside `write_escaped_string`. The
sets were written along with the ranking, which was not tuned past this point: a set by
someone else is the better judge.

### What stands first, and what a small budget cuts (2026-12-25)

A set asks whether the answer is in there. An agent reads the first screen, so 31 more questions
ask what is on it: a name, two words of one, a question, a path and a word, an error message, a
config key, a route. Ten are of this repository, the others of a Ruby and a Rust one that are
private. For each the file that should come first was written down from the sources before an
answer was seen, for 18 the line of code to be shown too; the ranking was then changed with these
answers in view, so they say what was wrong and not how it does where nobody looked. "Before" is
1.2.0. The answers of the nine sets above are the same before and after, 54 of 76.

|                             | right file first | among the first three | line shown |
| --------------------------- | ---------------- | --------------------- | ---------- |
| before                      | 22/31            | 23/31                 | 17/18      |
| after                       | 25/31            | 27/31                 | 18/18      |
| before, `budget_chars` 5000 | 12/31            | 12/31                 | 8/18       |
| after, `budget_chars` 5000  | 25/31            | 28/31                 | 18/18      |

Before, a small budget went to the uses and the callers, and the source asked for was what was cut.
What is still wrong: an error message is text in a string, which no index of definitions has (three
of the four asked for were missed), and a question whose words fit another definition as well.

`index.rank_lower` takes 0.3 of the score a definition would have as an answer. Measured on 32
questions about four public repositories, the file named by the setting being the wrong one that came
first (11), or the one with the answer (25):

| factor | the wrong file is first no more | the answer is still shown |
| ------ | ------------------------------- | ------------------------- |
| 0.6    | 8/11                            | 23/25                     |
| 0.3    | 11/11                           | 18/25                     |
| 0.15   | 11/11                           | 16/25                     |
| 0.05   | 11/11                           | 9/25                      |

### What the misses were, and what fixed them

| Miss (before)                                                    | Cause                                                                                                                                                                                | Fix                                                                                                                                                                                                      |
| ---------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| self `callers-default-base-dir`, `callers-resolve-symbol` (ulsp) | C++17 `namespace ulsp::cache {` was no scope, and `cache::f()` was looked up as the top-level `cache::f` only; `a::b::f()` was not even a reference                                  | `@name.path`: one module per segment (plugins/cpp/queries/facts.scm, the collector); qualified lookup from each enclosing scope outward (resolve/receivers.cpp); `a::b::f()` / `a::b::c::f()` references |
| dz `callers-symbols-touched-by-diff` (ulsp)                      | `@developerz/review` resolved to `src/index.ts` already; the name is not defined there but re-exported (`export * from './related-context'`), and re-exports were not imports at all | `@import.reexport` (ts/tsx/js facts.scm); lookups follow re-exports ≤ 8 deep (resolve/reexports.cpp), a barrel edit re-resolves the names it re-exports; package.json targets in `dist/` map to `src/`   |
| dz `callers-parse-related-context` (ulsp, still)                 | `apps/runner/src/modes/worker/review/context.ts` names `parseRelatedContext` only in a comment: a text match, not a reference                                                        | — (grep's answer, not a code fact)                                                                                                                                                                       |
| dz `def-build-managed-mcp-servers` (grep-read)                   | The defining file is not among the 5 files with the most matches                                                                                                                     | the baseline, as designed                                                                                                                                                                                |
| self `def-column-to-byte` (codegraph)                            | Its answer names the function but not the header it is declared in                                                                                                                   | —                                                                                                                                                                                                        |

### Why codegraph used half the tokens, and what changed

Side by side on the self tasks, `explore` spent its tokens on: candidate edges in
**Relationships** (`x.size()` → every `size` method: 300+ lines on `wildmatch`), the
walk spreading through those guesses and through namespaces (a C++ namespace contains
its whole file), whole namespace and caller bodies as source, and a budget filled to
the cap on every answer. codegraph shows the definition, each caller as its one line,
the callees as names. Now, when a query term names a symbol (`focused`, docs/engine/mcp.md):

- **Uses** list each reference site's line (`` path:line in `caller`: `code` ``), test
  sites folded per file — the call-site text a callers question needs, without bodies.
- Source is the named symbols only (3 per name); a body over 60 lines shows 40 + its last.
- The walk weighs a candidate edge 1/candidates and stops at namespaces, modules and
  files; Relationships (unfocused answers only) drop candidate edges.

### Reading the numbers

- **Calls**: one `explore` replaces 5–6 grep/read calls on both repos.
- **Tokens**: per correct answer `explore` now costs 1595 tokens on this repo (codegraph
  2293, grep-read 7667) and 877 on dz (grep-read 37177).
- **Answers**: `explore` answers every self task and as many dz tasks as grep-read; the
  one dz miss is a comment mention, which no index of code facts holds.

## Real tasks, with and without ulsp

`bin/qa tasks` gives a model the questions an agent has before it changes code, once with
the ulsp server and once without, and a program checks the answers. The sets are
[`evals/tasks/`](../../evals/tasks), each at its corpus pin. It is run by hand, before a release:
never by the gate, by CI or on a schedule.

| Set         | Repository | Tasks |
| ----------- | ---------- | ----- |
| `django`    | django     | 4     |
| `hono`      | hono       | 5     |
| `rack`      | rack       | 10    |
| `rack-deep` | rack       | 1     |

`django` and `rack-deep` are the tasks that are hard for a text search. They came after
[the results below](#2026-12-25-ulsp-120), which are of the other two.

| Kind         | Question                                                    | Truth, and where it comes from                                                                                                                  |
| ------------ | ----------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------- |
| `tests`      | which test files fail when this method raises on every call | the files that failed when `bin/qa truth` made it raise, the same in two runs                                                                   |
| `callers`    | every line that calls this method, not its namesakes        | written by hand; `bin/qa truth` has the method write down who calls it while the repo's tests run, and a caller that the list lacks is an error |
| `definition` | where is the thing that does X, in words                    | written by hand                                                                                                                                 |
| `unused`     | is this method used at all, and if so, where                | written by hand; for a method, no caller is seen running. "Used" counts only with a line that does use it                                       |

**Right** is the whole truth and nothing else; precision and recall say how far off a list was.

| Arm             | The session has                                                                                                                                                         |
| --------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `grep-baseline` | Read, Grep, Glob                                                                                                                                                        |
| `ulsp`          | the same and the ulsp MCP server: what a committed `.mcp.json` gives everybody                                                                                          |
| `ulsp-told`     | the same as `ulsp`, and the text we ask people to paste into their CLAUDE.md ([`packaging/agents/claude-code/CLAUDE.md`](../../packaging/agents/claude-code/CLAUDE.md)) |

No arm has Bash, so none can run the tests or start `ulsp` itself. The user's settings, hooks,
CLAUDE.md and other MCP servers stay out (`scripts/qa/evals/session.ts`). A run whose session
had other tools than its arm, a baseline whose transcript names ulsp, or an agent that changed a file
of the copy its runs share stops everything, and that run is not stored.

```bash
bin/qa corpus fetch django hono rack
bin/qa truth                       # do the truths still hold? rack and hono: some 10 minutes; installs gems, npm and pip packages in a scratch copy
ULSP_BIN=~/.local/bin/ulsp bin/qa tasks --model claude-haiku-5-5 --into evals/results/<date>-ulsp-<version>.json
bin/qa tasks --report evals/results/2026-12-25-ulsp-1.2.0.json   # the tables again, no model called
```

### 2026-12-25: ulsp 1.2.0

101 runs for $2.08, of the published 1.2.0 binary with Claude Code 2.1.358; at most 30 turns and
5 minutes each, none ran into either. haiku: two runs a task, and hono without the `ulsp` arm.
sonnet: one run of seven of the rack tasks. The box was busy (load 40 on 8 cores), so wall times
are a trend. Every row: [`evals/results/2026-12-25-ulsp-1.2.0.json`](../../evals/results/2026-12-25-ulsp-1.2.0.json).

| Model, set              | Arm           | Right | Runs that asked ulsp | Recall | Calls | Tokens read | Cost   |
| ----------------------- | ------------- | ----- | -------------------- | ------ | ----- | ----------- | ------ |
| claude-haiku-5-5, rack  | grep-baseline | 18/20 | 0/20                 | 97%    | 8.3   | 85837       | 0.55 ¢ |
|                         | ulsp          | 18/20 | 2/20                 | 97%    | 7.5   | 88751       | 0.53 ¢ |
|                         | ulsp-told     | 18/20 | 10/20                | 98%    | 7.0   | 90475       | 0.56 ¢ |
| claude-haiku-5-5, hono  | grep-baseline | 10/10 | 0/10                 | 100%   | 5.3   | 42866       | 0.32 ¢ |
|                         | ulsp-told     | 9/10  | 6/10                 | 100%   | 4.2   | 51769       | 0.36 ¢ |
| claude-sonnet-5-6, rack | grep-baseline | 7/7   | 0/7                  | 100%   | 6.1   | 57632       | 8.21 ¢ |
|                         | ulsp          | 7/7   | 7/7                  | 100%   | 4.4   | 51853       | 7.80 ¢ |
|                         | ulsp-told     | 6/7   | 7/7                  | 98%    | 4.4   | 49053       | 7.96 ¢ |

Calls, tokens and cost are means per run; tokens read are those of all turns, cached ones too.
Precision was 100% in every arm: nobody made a caller or a test up.

**ulsp made no answer more right.** Both models find nearly everything with grep in repositories
of this size (20 000 and 50 000 lines). The one task that anybody got wrong by substance is
`BodyProxy#close`, called on whatever a middleware returns: haiku missed the same one or two of
its 13 test files in all six runs, sonnet one of them in one run of three. The lost hono run named
the right function in one call and left out the line the checker reads.

**It costs more where one grep answers, and saves some where the question is transitive.** The
change of tokens read against the baseline, on the same tasks:

| Kind         | haiku, rack, told | haiku, hono, told | sonnet, rack | sonnet, rack, told |
| ------------ | ----------------- | ----------------- | ------------ | ------------------ |
| `tests`      | −4%               | −20%              | −28%         | −29%               |
| `callers`    | +67%              | +50%              | +52%         | +60%               |
| `definition` | +31%              | +75%              | +123%        | +33%               |
| `unused`     | +6%               | +28%              | +49%         | +24%               |

Sonnet's −28% is mostly one task: `BodyProxy#close` took it 24 calls without ulsp and 12 with it.
Over its six other tasks ulsp cost 45% more tokens (told: 18%). One run a cell is thin: read the
direction, not the figure.

### What the losses are made of

Seen on 1.2.0. The last column is what 1.4.0 answers to the same questions, asked on 2026-12-28 without a
model, of both repositories as they were that day and not at the tasks' pins.

| Seen                                                                                                                                                                                                                                                                  | Where                                              | In 1.4.0                                                                                                                                                                                               |
| --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| haiku greps first: with the server alone it asked ulsp in 2 of 20 runs, and with our instructions in 16 of 30                                                                                                                                                         | the server's instructions, `explore`'s description | not asked again: it takes a model                                                                                                                                                                      |
| `explore` was the only tool used, but for one `impact` in 101 runs: `impact` answers "which tests" and `relations` "who calls", and Claude Code shows both by name only until asked                                                                                   | the tool descriptions                              | not asked again                                                                                                                                                                                        |
| All 13 runs that asked `explore` for callers grepped for them too: asked for `Rack::Request::Env#set_header`, it lists 12 of the 20 lines and "+8 more", and all 24 of the two namesakes in `Rack::Response`, 10 KB against grep's 3                                  | `engine/src/mcp/tools/explore_sites.cpp`           | **gone since 1.3.0.** All 34 uses are listed, the 16 outside tests with their code, and the namesakes are one line: 5 KB in all                                                                        |
| `relations` gives a caller's definition line, not the line of the call                                                                                                                                                                                                | `engine/src/mcp/tools/relations.cpp`               | **gone since 1.3.0**: `at lines 219, 221` after each caller, a guessed one too                                                                                                                         |
| A word of the question that is somebody's name wins: "(Node, Deno, Bun, …)" is answered with three classes `Node`, "too many files" with the CSS class `file` of `contrib/rdoc.css`                                                                                   | the ranking of `explore`                           | **gone since 1.3.0**, both of them: the words of a list count as one, and the classes of a style sheet rank below code. The answers are still not the right ones: see below                            |
| `impact` stops at depth 3 and so leaves `test/spec_static.rb` out for `clean_path_info` (it is 4 deep) and names 8 of the 13 test files of `BodyProxy#close`, the guessed ones included. Since then its tests have no depth, and the answer says where the others are | the default depth of `impact`                      | the walk to the tests has no limit since 1.3.0, and guessed test files are listed apart as possible: 14 of them for `BodyProxy#close`. For `clean_path_info` it still names `test/spec_utils.rb` alone |
| `affected` gives up on rack: for each of the three methods all 55 files under `test/`, fixtures too. Since then [measured over whole projects](#which-tests-run-it-held-to-what-ran-2026-12-28)                                                                       | `engine/src/cli/verbs_affected.cpp`                | not asked again                                                                                                                                                                                        |
| `c.req.header()` in hono: none of the 19 calls proven, each "candidate 1 of 8", though `Context.req` is a getter with a declared type                                                                                                                                 | the TypeScript types                               | still so: 148 guesses, each "candidate 1 of 5"                                                                                                                                                         |
| The tools and instructions add 1500 tokens to every turn, 2250 with the CLAUDE.md text                                                                                                                                                                                | the tool descriptions                              | not measured again                                                                                                                                                                                     |

What `explore` still misses in those two questions is the vocabulary. What "refuses" an upload with "too
many" files is called `check_file_part_limit` there, and what "finds out" where the application "is running"
is `getRuntimeKey`; neither has a doc comment that says it another way. `explore` leads with `UploadedFile`
and with `runWithRenderContext`, and its summary names the words nothing here has (`nothing here says
"refuses", "holds"`). Asked with the code's own word, `search` for "runtime detection node deno bun" has
`getRuntimeKey` fourth.

### Limits

- Both repositories are public and small, and the models know them: haiku asked for
  `getRuntimeKey` by name before it had seen it. A large or private one may well come out
  otherwise, in favour of either arm.
- The tasks have an answer that can be listed. Whether the change that follows is better is not
  measured.
- One or two runs a task show a big difference, not a small one.

## Which tests run it, held to what ran (2026-12-28)

`bin/qa affected` asks for the tests of a function and holds the answer to the test files that ran it.
Those were recorded once, by a run of each suite under a tracer (`evals/ran/*.json`, `scripts/qa/ran/`):
479 functions of rack, 400 of hono, 6,800 of django, of which 300 were asked. Of hono's, one whose body is
a single expression (`(c) => c.res`) was not seen running when that was recorded: none of those was asked.

- **Recall**: of the test files that run the function, how many are listed.
- **Precision**: of those listed, how many run it. Running a function is less than failing when it
  breaks, so no list can be held to 100%.

| Project | Asked                           | Recall | Precision | Files listed, of all |
| ------- | ------------------------------- | -----: | --------: | -------------------: |
| rack    | `affected`, 1.4.0               |   100% |      9.6% |           39.9 of 40 |
|         | `affected`                      |   100% |     14.2% |           28.4 of 40 |
|         | `affected --sure`, `impact`     |  39.8% |     77.6% |                  2.1 |
|         | `impact`, its possible ones too |  54.0% |     42.2% |                  5.2 |
| hono    | `affected`, 1.4.0               |  99.2% |      8.3% |          64.1 of 105 |
|         | `affected`                      |   100% |      8.3% |          64.3 of 105 |
|         | `affected --sure`, `impact`     |  48.2% |     49.2% |                  5.2 |
|         | `impact`, its possible ones too |  87.9% |     40.7% |                 11.5 |
| django  | `affected`                      |  99.9% |      5.5% |           739 of 749 |
|         | `affected --sure`, `impact`     |   8.8% |     18.8% |                 19.1 |
|         | `impact`, its possible ones too |  41.7% |     14.5% |                  117 |

What that says to somebody who asks:

- **`impact` is where to start, and no list to rely on.** It names 9 to 48 of 100 test files that run
  the change, and of those it names 19 to 78 of 100 do. So it says at the end how to get every one.
- **`affected` misses no test in rack and hono, and is short where the code is.** For 121 of the 479
  functions of rack it lists five files or fewer, mostly one, where 1.4.0 listed all 40. For a function
  that everything goes through (`Rack::Request`, `Rack::Utils`) it still lists them all.
- **For django it is the whole suite, nearly always**, and the answer says so with the reason. The walk
  to the tests is not at fault. Of 60 functions looked into, 56 reach the same component of 588 places
  where a program or a request starts, and for 54 of the 58 with every test on the list no proven way
  leads to any such place, only guesses: `register`, `handle` or `execute` on a value that nothing
  types. To leave out the rule that a framework may start what is reached is no way out: by an estimate
  on the exported graph the lists would still have some 615 files, and lack 9 of 100 tests. **What
  would shorten them is fewer guesses at those names**, which is a matter of types (what
  `self.handle()` and `site.register()` are called on), not of `affected`. `--sure` lists 19 files
  there, and misses nine of ten.

What was tried and is not worth it: to treat a class with its bases and subclasses, all in the project,
like one that stands alone ([known-limits.md](../analysis/known-limits.md)). On the exported graph of
rack that gives 26.9 files where the rule as it is gives 26.6.

Two functions of django miss a test, `querystring` and `ifchanged`. Both are tags that a template calls
by name, in a file that only a list in django's own engine names. Two more had a short list and no word
about it, for a test of their own hid who else starts them: a check behind a registry, and the test
runner that a setting names, which missed hundreds. They are whole since 1.5
(`CliAffectedEvery.ATestOfItsOwnDoesNotBoundWhatAFrameworkStarts`).

## Model-in-the-loop: sidekiq (defined, not yet run)

A separate, model-in-the-loop benchmark asks an agent real questions about sidekiq pinned
at `1b9e2c30c168a1733c748872fce813f0c7938d6d` (v8.1.8,
[`tests/corpus/manifest.json`](../../tests/corpus/manifest.json)). Suite:
[`evals/suites/sidekiq.json`](../../evals/suites/sidekiq.json), ten cases across four
truth kinds: which tests must run, every caller with `path:line`, where a symbol is
defined, and a used/unused verdict. The tests-to-run truths are the cases that fail when
the method is broken at its pinned line; they live in each case's `exact` checks, which
`bun test scripts/qa/evals/agent-results.test.ts` applies to every recorded answer.
The mutation commands, source replacements and observed failures are recorded in
[`tests-to-run.md`](../../evals/rubrics/tests-to-run.md). Answers are JSON objects:
`files` and `tests` arrays for tests-to-run, a `callers` array for caller sites,
`location` for a method definition, and separate `verdict` and `callers` fields for
unused checks. Exact checks compare complete field values or complete unordered sets,
not substrings, so a negation, an extra invented caller or an unrelated line number cannot satisfy them.
Full-suite mutations also fail actor tests outside the method-specific test files;
the rubric records every new failure separately from an unchanged baseline failure.
A test counts by its `it` name, or whole as minitest prints it, which is `printed` of the check
(`Actors::scheduler#test_0002_can schedule`): another class or number in front is another test. No
question says where the failures are, and that some are in the actor tests is part of the answer.
`rubrics/tests-to-run.md` and `rubrics/unused.md` add the two judge scales; the definition
and caller cases reuse `navigation.md` and `impact.md`.

| Arm             | Condition |
| --------------- | --------- |
| `grep-baseline` | grep-only |
| `ulsp`          | with ulsp |

The raw `evals.json` report stores the run record (including tool calls and token counts)
and three exact grading fields: `missed` for missing truths, `diagnostics` for format
errors and unexpected entries, and `exactFailures` as a compatibility list of failures,
not a missing-truth count. Each absent set member counts as one missed truth. For
`callers-retrieve-work`, malformed JSON and an invalid `callers` field each miss the same
four expected sites as `{"callers":[]}`. Only the malformed answers carry format diagnostics.
Invented callers are diagnostics, not additional missed truths.

Measured-result validation recomputes those grading fields and checks that the recorded
`right` flag and `right` or `wrong` verdict agree with whether `exactFailures` is empty.
A successful record with an empty or whitespace-only answer cannot complete a measurement,
even with positive tool-call and token counts and a consistent wrong verdict. The eval
runner records it with `isError: true`, preserves its answer and usage alongside all other
results in `evals.json`, and returns nonzero. Judge
preflight rejects such a record before any judge calls and leaves any previous output
unchanged, even if a valid record precedes it.

`bin/qa evals --suite sidekiq` produces the traces; `bin/qa judge`
scores them blind against the rubrics. Run by hand before a release, never in CI and never
on a schedule: it needs a model (qa.md, "Never in the gate"). This is distinct from the
offline tables above, which need no model and answer different questions.

[`evals/results/sidekiq-agent.json`](../../evals/results/sidekiq-agent.json) is the checked-in
result file, checked by `bun test scripts/qa/evals/agent-results.test.ts`. It holds **no
run and no rows**: what a model does with ulsp is measured in
[the tasks above](#real-tasks-with-and-without-ulsp), which a program checks without a judge.
These grading contract corrections add no measurements.
