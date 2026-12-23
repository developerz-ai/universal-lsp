# 22 — QA: proving it works, keeps working, and beats the baseline

> Part of [overview.md](overview.md). Runs alongside every slice; owns the shared harnesses. Gates M5 (dz cutover).
> Owner agent: `engine-dev` (harness) + every subsystem owner (their suites). Area: `tests/`, `tests/qa/`, `tests/fuzz/`, `tests/corpus/`, `evals/`, `docs/standards/testing.md`.

## QA layers (cheapest first; each has one home)

| Layer             | What                                                                                                                                                                                                                 | Where                                                                                          | When                                                                                                 |
| ----------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------- |
| Unit + property   | Pure functions, invariants, seeds pinned                                                                                                                                                                             | per-subsystem `tests/<sub>/`                                                                   | every PR (scoped by the change detector)                                                             |
| Golden            | FileFacts, edges, tool outputs, CLI stdout, LSP replays                                                                                                                                                              | `tests/**/fixtures/` + `--update-golden`                                                       | every PR                                                                                             |
| Sanitizers        | ASan+UBSan for everything; TSan for `concurrency`-labelled suites                                                                                                                                                    | presets `asan`, `tsan`                                                                         | PR, scoped to affected subsystems; full run on main                                                  |
| Fuzz              | `fuzz_load` (graph-lite v2), `fuzz_roundtrip`, `fuzz_jsonrpc`, `fuzz_lsp_frames`, `fuzz_extract`, `fuzz_gitignore`, `fuzz_position`, `fuzz_types`                                                                    | `tests/fuzz/` (graph-lite's live under `tests/graph-lite/fuzz/`)                               | PR 30 s per touched target; `--deep` 30 min each; corpus checked in; crashes become regression seeds |
| Crash consistency | graph-lite saves + engine checkpoints under kill-at-every-step                                                                                                                                                       | failure-injection shim                                                                         | PR (Linux)                                                                                           |
| Differential      | **vs codegraph** on the corpus: same queries, compare reached-symbol sets; every difference triaged into "ours wrong", "theirs wrong" or "both acceptable" and recorded                                              | `tests/qa/differential/` (dev-time; codegraph never at runtime or in the gate's critical path) | weekly, plus before cutover                                                                          |
| Ground truth      | def/ref precision and recall vs SCIP indexes produced offline (10)                                                                                                                                                   | `tests/corpus/scip/`                                                                           | `--deep`; ±1 pt gate                                                                                 |
| Corpus smoke      | Index the pinned real repos (23) with no crash, bounded parse error rate, recorded metrics                                                                                                                           | `tests/corpus/`                                                                                | `--deep`                                                                                             |
| Self-containment  | Run the suite in a container with **no** compilers, language toolchains, git or network (spec §13, ADR 0003)                                                                                                         | `tests/qa/sandbox/Dockerfile`                                                                  | `--deep` + release                                                                                   |
| Soak              | 1 h: 2 LSP clients + 3 MCP agents + 2 projects + a random edit storm. Flat RSS, zero errors, p99 within budget                                                                                                       | `tests/qa/soak/`                                                                               | `--deep`                                                                                             |
| Platform          | Linux x64/arm64, macOS arm64, Windows x64 (graph-lite Windows suite finally runs)                                                                                                                                    | CI matrix                                                                                      | main + weekly                                                                                        |
| Agent evals       | Pinned-SHA repos with fixed questions and tasks. Arms: grep+read baseline / codegraph / ulsp. Report tokens, tool calls, wall time, answer quality (LLM-judged against rubric + exact checks) and tool-adoption rate | `evals/` (Bun-TS harness; runs Claude Code / Codex headless)                                   | weekly + before each release; **never in the PR gate**                                               |
| Dogfood           | This repo's own `.mcp.json` points at `ulsp serve --mcp` instead of `codegraph serve --mcp` as soon as M3 ships                                                                                                      | `.mcp.json`                                                                                    | continuous                                                                                           |

## Rules

- Bug, then a reproducing test that ran red, then the fix (CLAUDE.md). Fuzz crashes
  and soak failures always become a checked-in regression case.
- Every published number (README, benchmarks) comes from a harness with pinned
  inputs and states its baseline (the code-review-graph honesty rule: grep-agent
  baseline, not whole-corpus).
- Flaky test means quarantine with an issue link and a 7-day deadline. Never retry-until-green.

## Files

`tests/qa/{differential,sandbox,soak}/`, `tests/fuzz/CMakeLists.txt` (`fuzz`
preset), `evals/{suites,repos.json,rubrics,run.ts}`, `docs/standards/testing.md`
(adds fuzz, soak, eval and differential sections), CTest labels `unit`,
`integration`, `concurrency`, `corpus`, `soak`.

## Done when (gates the M5 cutover)

- `bin/check --deep` green on `main` before each release; zero open fuzz crashes; soak flat.
- Evals: ulsp ≤ codegraph on tokens-per-task and ≥ on answer quality across all suites, and adoption rate ≥ codegraph's.
- The differential triage has no "ours wrong" item open.
