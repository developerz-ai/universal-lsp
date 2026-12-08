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
`bench/evals/tasks/` (`self.json`: this repo). A set that quotes private code (the dz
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

2026-12-08, clang -O2 `release` preset (`build/prof/ulsp`), codegraph 1.6.7. Box: 16
cores, shared and badly oversubscribed (load average 86–90 during the runs), so wall
times are a ceiling, not a claim; tokens, calls and answers do not depend on load.

**self** — this repo, 2717 files, 12 tasks. `ulsp init` 9.5 s, `codegraph init` 141.8 s.

| arm       | answered | calls / task | tokens / task (median) | tokens / answer | wall / task (median) |
| --------- | -------- | ------------ | ---------------------- | --------------- | -------------------- |
| grep-read | 12/12    | 5.50         | 6574                   | 7160            | 70 ms                |
| ulsp      | 11/12    | 1            | 4662                   | 5095            | 184 ms               |
| codegraph | 11/12    | 1            | 955                    | 2451            | 940 ms               |

Hook: p50 95 ms, p99 227 ms, a hint on 12/12 Greps.

**dz** — the developerz.ai monorepo (TypeScript), 24186 files, 9 tasks (task set out of
tree). `ulsp init` 47.0 s. codegraph not run (its init took 598 s on this repo, research.md).

| arm       | answered | calls / task | tokens / task (median) | tokens / answer | wall / task (median) |
| --------- | -------- | ------------ | ---------------------- | --------------- | -------------------- |
| grep-read | 8/9      | 5.44         | 27560                  | 37269           | 153 ms               |
| ulsp      | 7/9      | 1            | 2729                   | 4189            | 692 ms               |

Hook: p50 608 ms, p99 1.51 s wall — over the 300 ms target on this box; its CPU time is
0.2 s (user 0.18 s, sys 0.02 s per call, `/usr/bin/time`), so the wall time is mostly
waiting for a core. Re-measure on an idle box before calling the target met or missed.

### What the misses are

| Miss                                                     | Cause                                                                                                                                                                                                                              | Owner                          |
| -------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------ |
| self `callers-default-base-dir` (ulsp)                   | C++17 nested namespace definitions (`namespace ulsp::cache {`) are not scopes for the C++ plugin: definitions inside are unqualified, so `cache::default_base_dir(...)` calls resolve nowhere. `namespace a { namespace b {` works | plugins/cpp (facts.scm)        |
| dz `callers-parse-related-context`, `…-symbols-touched…` | Calls through a workspace package import (`from '@scope/review'`) are not resolved to the package's source: no package-name → directory mapping                                                                                    | analysis resolution (slice 10) |
| dz `def-build-managed-mcp-servers` (grep-read)           | The defining file is not among the 5 files with the most matches                                                                                                                                                                   | the baseline, as designed      |
| self `def-column-to-byte` (codegraph)                    | Its answer names the function but not the header it is declared in                                                                                                                                                                 | —                              |

Also found: `ulsp init` aborts on the whole dz repo (an SCSS interpolation `#{$at + 22%},`
and one TS test file yield an empty definition name at `SymbolKey::make`). PR #75 fixes
it (zero-width names, per-file failure isolation); until it lands, the dz run excludes
those two paths in the scratch copy's `ulsp.toml`.

### Reading the numbers

- **Calls**: one `explore` replaces 5–6 grep/read calls on both repos.
- **Tokens**: on the large repo the grep-read agent reads whole big files: one answer
  costs 37k tokens against 4.2k for `explore` (8.9×). On this repo's small files the gap
  is 1.4×. codegraph's answers are the smallest; they hold less source per symbol.
- **Answers**: grep-read answers more definition/caller questions than `explore` today;
  every `explore` miss above is a resolution gap, not a ranking or budget one.
