# Agent evals (offline)

Does one ulsp call replace the grep-and-read loop an agent runs without it? Measured
without a model, so a run is free, reproducible and offline:
`bun run bench/evals/run.ts` (harness: `bench/evals/run.ts`, pure logic and its tests:
`scripts/qa/evals/offline.ts`). The model-in-the-loop evals — real `claude -p` sessions,
MCP adoption rate, judged answers — are `bin/qa evals` ([qa.md](qa.md)); they cost money
and are not reproducible, so they are a periodic check, not this table.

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
`rubrics/tests-to-run.md` and `rubrics/unused.md` add the two judge scales; the definition
and caller cases reuse `navigation.md` and `impact.md`.

| Arm             | Condition |
| --------------- | --------- |
| `grep-baseline` | grep-only |
| `ulsp`          | with ulsp |

A run records right/wrong, `missed` facts, tool calls and tokens (input + cache read +
output) for each arm. `bin/qa evals --suite sidekiq` produces the traces; `bin/qa judge`
scores them blind against the rubrics. Run by hand before a release, never in CI and never
on a schedule: it needs a model (qa.md, "Never in the gate"). This is distinct from the
offline tables above, which need no model and answer different questions.

[`evals/results/sidekiq-agent.json`](../../evals/results/sidekiq-agent.json) is the checked-in
result file, checked by `bun test scripts/qa/evals/agent-results.test.ts`. It holds **no
run and no rows**. The historical trial reported `Not logged in · Please run /login`.
This round did not invoke that backend: account policy forbids it, and the harness
only supports it. An authenticated, account-approved backend and matching harness
support are required before recording both arms and citing any comparison.
This PR defines the suite, not a completed measurement for issue #445. The README's
marked comparison is rendered and checked from the result rows by
`scripts/readme.test.ts` (`ULSP_REGENERATE=1` to regenerate it).
