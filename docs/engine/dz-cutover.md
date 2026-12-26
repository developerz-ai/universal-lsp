# dz cutover

Contract between `ulsp` and the sibling repo `developerz.ai` (dz), which replaces
codegraph with `ulsp` ([plan 101 slice 26](../plans/2026/12/07/101-finish-engine-replace-codegraph/26-dz-cutover.md)).
This repo ships the contract tests and this doc; the dz-side PRs are dz's.
`scripts/dz-cutover.test.ts` pins every row: a renamed test, or a row with
neither a test nor `GAP`, fails it. As of 2026-12.

## Contract

Test refs: `file::Suite.Name` = gtest, `file::words~of~title` = bun `it(...)`, `CMakeLists.txt::name` = a CTest registered with `add_test(NAME name ...)`.

| #   | dz relies on                                                                          | Proven by                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| --- | ------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1   | stdio MCP; project = process cwd; `projectPath` optional                              | `tests/engine/cli/serve_smoke_test.cpp::ServeSmoke.McpAnswersAndExitsOnEof` (stdio); `tests/engine/daemon/runner_process_test.cpp::RunnerProcessTest.ManyRunnersOnTwoReposElectOneWriterEachAndHandOver` (cwd picks the repo); `tests/engine/daemon/daemon_process_test.cpp::DaemonProcessTest.ADaemonSessionExploresTheRepositoryItsProjectPathNames` (`projectPath`)                                                                                                                                                                                                                                                    |
| 2   | `explore` text: blast-radius line + source-block format                               | `tests/engine/mcp/dz_format_test.cpp::EngineMcpDzFormat.TheCopiedRegexesReadDzsOwnSamples`; `tests/engine/mcp/dz_format_test.cpp::EngineMcpDzFormatLive.ExploreParsesWithDzsRegexes`; `tests/engine/mcp/dz_format_test.cpp::EngineMcpDzFormatLive.ZeroCallersReadsAsDzExpects`; `tests/engine/mcp/dz_format_test.cpp::EngineMcpDzFormatLive.RepoQaFindsCitations`                                                                                                                                                                                                                                                         |
| 3   | A call that cannot be answered truthfully is never success text (**changed**, below)  | `tests/engine/mcp/mcp_conformance_test.cpp::EngineMcpConformance.AnUnindexedWorkspaceAnswersWithoutInit`; `tests/engine/mcp/mcp_conformance_test.cpp::EngineMcpConformance.BadArgumentsAreToolErrorsNamingTheFix` (unusable path); `tests/engine/mcp/mcp_conformance_test.cpp::EngineMcpConformance.APassedDeadlineAnswersPartialWithRetryAfter`; `tests/engine/mcp/mcp_server_test.cpp::EngineMcpServer.AFailingToolIsAnIsErrorResultWithTheFix`.; `tests/engine/mcp/mcp_conformance_test.cpp::EngineMcpConformance.AColdWorkspaceOutOfTimeIsNeverSuccessShaped` (cold, out of time: `isError` or `partial`, never `ok`) |
| 4   | `--version` bare semver; `init` repairs; `sync` prints changed count; exit = verdict  | `tests/engine/cli/CMakeLists.txt::engine_cli_smoke.version` (ctest); `tests/engine/dz_contract/dz_contract_test.cpp::DzContract.Item4InitRepairsAHalfWrittenIndex`; `tests/engine/dz_contract/dz_contract_test.cpp::DzContract.Item4SyncPrintsChangedCount`; `tests/engine/cli/cli_verbs_test.cpp::CliVerbs.ExitCodeTable`                                                                                                                                                                                                                                                                                                |
| 5   | Usable-index marker file dz can `stat`                                                | `tests/engine/dz_contract/dz_contract_test.cpp::DzContract.Item5MarkerIsWrittenOnlyByInitAndSync`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| 6   | Snapshot under a live writer, then fast sync to another sha                           | `tests/engine/dz_contract/dz_contract_test.cpp::DzContract.Item6SnapshotUnderALiveWriterThenFastSyncAnotherSha`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| 7   | Worktrees get an index (overlay on the base)                                          | `tests/engine/dz_contract/dz_contract_test.cpp::DzContract.Item7WorktreeOverlaysTheMainCheckoutIndex`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| 8   | Runner mode: no detached daemon; exits on EOF; no `$HOME` registry; writes only cache | `tests/engine/cli/serve_smoke_test.cpp::ServeSmoke.McpAnswersAndExitsOnEof` (EOF); `tests/engine/daemon/runner_process_test.cpp::RunnerProcessTest.RunnerModeCreatesNoFileOutsideTheCacheDirectory`; `tests/engine/dz_contract/dz_contract_test.cpp::DzContract.Item8VerbsWriteOnlyTheCacheDirAndTheMarker`; `tests/engine/cli/serve_smoke_test.cpp::ServeSmoke.McpRunnerExitsWhenItsParentDies` (parent death)                                                                                                                                                                                                           |
| 9   | Zero egress                                                                           | `scripts/lint/no-network.test.ts::passes~the~real~tree` (guard `scripts/lint/no-network.ts`; only `ulsp update`, `ulsp plugin install`, `ulsp plugin update` and the opt-in update notice may connect, ADRs 0016 and 0018)                                                                                                                                                                                                                                                                                                                                                                                                |
| 10  | Handshake < 30 s, call < 10 s (ours: ≤ 1 s warm, ≤ 300 ms p99)                        | Call: `scripts/perf/gate.test.ts::fails~a~regression~past~tolerance~and~names~it` (gate logic) + `.github/workflows/perf.yml` over `bench/baselines/*.json` ([performance.md](performance.md)). Handshake: `tests/engine/cli/serve_smoke_test.cpp::ServeSmoke.AWarmMcpHandshakeIsWithinASecond` (spawn to exit, warm index); `tests/engine/mcp/mcp_conformance_test.cpp::EngineMcpConformance.TheHandshakeAnswersWhileTheFirstIndexIsStillHeld` (it waits for no index)                                                                                                                                                   |
| 11  | Tarballs `linux-x64`/`linux-arm64` + `SHA256SUMS`, immutable versioned releases       | `scripts/release/package.test.ts::puts~bin/ulsp~one~directory~deep,~so~--strip-components=1~yields~bin/ulsp`; `scripts/release/manifests.test.ts::renders~every~template~with~the~version~and~each~asset~sum`; `scripts/release-parity.test.ts::builds~every~target~the~packager~knows,~and~refuses~to~sign~fewer`. GAP: release immutability is a rule in [releasing.md](releasing.md), untested                                                                                                                                                                                                                         |

## Contract #3 changed (ADR 0015)

[ADR 0012](../architecture/decisions/0012-agent-surface-mcp-tools.md) said a missing
index is `isError`. [ADR 0015](../architecture/decisions/0015-lazy-workspaces-and-cross-process-sharing.md)
superseded that: **an unindexed workspace is indexed on demand by the first call
naming it; there is no `ulsp init` step.** dz must not treat "no marker" as "fail".

What dz can rely on now (`engine/src/mcp/code_tools.cpp`, `run_tool`):

| Situation                                                                         | Result                                                                                                                                                                                                                           |
| --------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Cold repo, first call                                                             | Answers. Files the call names + their imports are indexed first, the rest follows. While any file is pending: `status: partial`, `retry_after: 1s`, never `ok` or `not_found`. `index:` line shows pending count; `settle` waits |
| Deadline (default 8 s) hit, a snapshot exists but lacks the call's files          | The same, with what it waited for. **Not** `isError`                                                                                                                                                                             |
| Deadline hit before the first snapshot (a cold repo, or a cache still being read) | `isError` with `cause:` / `fix:` / `retry:`, `retry_after: 2s`. Which of the two a cold repo gets is a race; both mean "retry" (`EngineMcpConformance.AColdWorkspaceOutOfTimeIsNeverSuccessShaped`)                              |
| `projectPath` not a directory, wrong type, bad argument                           | `isError` naming the fix                                                                                                                                                                                                         |
| Symbol not found                                                                  | `not_found` with nearest matches. Not an error                                                                                                                                                                                   |

dz-side: drop any "marker missing -> fail" gate on the MCP path; treat
`status: partial` as "retry after `retry_after`", not as success. The marker (#5)
remains for the CLI flows (`init`, `sync`, `status --strict`).

## dz-side checklist

Paths are in `../developerz.ai`. One batch of PRs, dz's own gate.

- [ ] Server name, tool names, command: `packages/agent/src/mcp/codegraph.ts:31,38-54`, `mcp-json.ts:226-256,542-550`, `packages/mcp/src/managed-servers.ts:117-135` (our tool names, no alias: `explore`, not `codegraph_explore`; ADR 0012)
- [ ] Binary pin/install: `apps/runner/src/codegraph-binary.ts:108-174` (pin the ulsp release + digests from `SHA256SUMS`)
- [ ] Index predicate + verbs: `apps/runner/src/codegraph-index.ts:17-105`, `modes/setup/index.ts:122-161`
- [ ] Review lane: `modes/worker/review/at-head-index.ts` (`VACUUM INTO` -> `ulsp index snapshot` + overlay), `grounding.ts:39-68`
- [ ] Tool callers: `repo-qa.ts:83`, `harness/code-index.ts:122-193`, `scout/executor.ts:1028-1074`
- [ ] Worktree lane: `worktree-contract.ts:230-262` (remove the blind spot)
- [ ] Hygiene/gardener: `hygiene/finding.ts:293-308`, `scan.ts:602-647`, `cron/gardener.ts:263-325` (drop `upgrade`; no daemon logs to reap)
- [ ] Prompts, docs, evals: `CLAUDE.md:29`, `.claude/commands/*`, `prompts/versions.ts:132,174`, `evals/suites/review-grounding.ts:145`, `apps/runner/docs/codegraph-on-the-box.md`
- [ ] Contract #3: no marker gate on MCP. Retry after `retry_after` on **both** cold-timeout answers: `status: partial` (`retry_after: 1s`, not an error) and `isError` with `retry_after: 2s` (no snapshot yet); treat neither as an answer
- [ ] After parity: `impact` with `diff` (review lane), `settle` (coding lane), `symbol` (scout)

## Rollout

1. **Shadow**: dz runs both, serves codegraph's answer, logs ulsp's answer + latency in a separate audit field. No dual path in ulsp.
2. **Eval gate**: dz review-grounding evals + [our evals](evals.md) equal or better.
3. **Flip per lane**: review, then scout, then coding; one dz PR each.
4. **Delete codegraph** from dz: binary pin, hygiene, gardener lines.

## Metrics to record

Before (codegraph) and after (ulsp), in the slice's status evidence:

| Metric            | Source                                    |
| ----------------- | ----------------------------------------- |
| Review `*_ms` p50 | dz review lane timings                    |
| Index bytes       | size of the index/cache dir on the box    |
| Box RSS           | runner process RSS, steady state and peak |
