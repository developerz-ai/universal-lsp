# 26 — Replace codegraph in developerz.ai (dz)

> Part of [overview.md](overview.md). Depends on: 13, 14, 16, 22 gates, 24 release. Final milestone M5.
> Area: **the sibling repo** `../developerz.ai` (its own PRs, its own gate). This repo ships only the contract tests and docs.
> Paths below are relative to `developerz.ai/`; the full inventory is in the survey summarized in research.md §dz.

## Contract (what ulsp must satisfy; each item is a test in `tests/engine/dz_contract/`)

| #   | Contract                                                                                                     | Our side                      |
| --- | ------------------------------------------------------------------------------------------------------------ | ----------------------------- |
| 1   | stdio MCP; project = process cwd; `projectPath` optional                                                     | 13, 14                        |
| 2   | `explore {query}` text: blast-radius line regex + source-block format                                        | 13 golden + regex test        |
| 3   | A missing/unusable index gives `isError`/failed handshake, never success text                                | 13                            |
| 4   | `--version` bare semver; `init` repairs; `sync` cheap, prints changed count; exit codes are verdicts         | 14                            |
| 5   | Usable-index marker file dz can `stat`                                                                       | ADR 0014                      |
| 6   | Snapshot under live writer, then fast sync to another sha                                                    | 12 `index snapshot` + overlay |
| 7   | Worktrees get an index (overlay on the base)                                                                 | 08, 12                        |
| 8   | No detached daemon in runner mode; exits on EOF/parent death; no `$HOME` registry; unrotated logs impossible | 16 runner mode                |
| 9   | Zero egress                                                                                                  | no network code (16)          |
| 10  | Handshake < 30 s (ours ≤ 1 s warm), call < 10 s (ours ≤ 300 ms p99)                                          | 23                            |
| 11  | Tarballs `linux-x64/arm64` + `SHA256SUMS`, immutable versioned releases                                      | 24                            |

## dz-side change list (executed as PRs in `developerz.ai`, one batch)

| Area                              | Files (from the survey)                                                                                                                                 |
| --------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Server name, tool names, command  | `packages/agent/src/mcp/codegraph.ts:31,38-54`, `mcp-json.ts:226-256,542-550`, `packages/mcp/src/managed-servers.ts:117-135`                            |
| Binary pin/install                | `apps/runner/src/codegraph-binary.ts:108-174` (pin ulsp release + digests; download is ~10× smaller)                                                    |
| Index predicate + verbs           | `apps/runner/src/codegraph-index.ts:17-105`, `modes/setup/index.ts:122-161`                                                                             |
| Review lane                       | `modes/worker/review/at-head-index.ts` (replace `VACUUM INTO` with `ulsp index snapshot` + overlay), `grounding.ts:39-68`                               |
| Tool callers                      | `repo-qa.ts:83`, `harness/code-index.ts:122-193`, `scout/executor.ts:1028-1074`                                                                         |
| Worktree lane                     | `worktree-contract.ts:230-262`: remove the blind spot (worktrees now get an index)                                                                      |
| Hygiene/gardener                  | `hygiene/finding.ts:293-308`, `scan.ts:602-647`, `cron/gardener.ts:263-325` (drop `upgrade`; no daemon logs to reap)                                    |
| Prompts, docs, evals              | `CLAUDE.md:29`, `.claude/commands/*`, `prompts/versions.ts:132,174`, `evals/suites/review-grounding.ts:145`, `apps/runner/docs/codegraph-on-the-box.md` |
| New tools to adopt (after parity) | `impact` with `diff` in the review lane (replaces regex-parsed blast radius), `settle` after coding-lane edits, `symbol` for scout                      |

## Rollout

1. **Shadow**: dz runs both, serves codegraph's answer, and logs ulsp's answer + latency (a dz-side flag-free A/B: a separate audit field, no dual path in ulsp).
2. **Eval gate**: dz's own review-grounding evals + our 22 evals equal or better.
3. **Flip per lane**: review, then scout, then coding. Each flip is one dz PR.
4. **Delete codegraph** from dz (binary pin, hygiene, gardener lines): one path, replaced completely.

## Done when

- dz runs on ulsp in every lane, the codegraph code is deleted, and the fleet metrics (review `*_ms` p50, index bytes, box RSS) are recorded before/after in status evidence.
