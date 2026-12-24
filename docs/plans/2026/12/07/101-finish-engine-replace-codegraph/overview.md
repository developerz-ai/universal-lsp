# 101 — Finish the engine, QA it, replace codegraph

## Goal

Take Universal LSP from "graph-lite core + tooling" to a shipped, QA'd, native
code-intelligence engine. It should be the fastest and leanest tool that AI coding
agents (Claude Code, Codex, dz) and editors can use: one static C++ binary, 50+
languages, MCP + LSP + CLI, one daemon for many projects, and zero external
processes. It is good enough to **replace codegraph in `../developerz.ai`** and to
beat every comparable tool on published, honest benchmarks.

## Context (verified 2026-12-07 at `b223a29`)

| Area                                       | State                                                                                                                                                        |
| ------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| graph-lite                                 | Model, C ABI (45 exports), BFS/DFS/paths and persistence v1 shipped. **Not CSR, no mmap, no fuzz.** `graph-lite.h` and `store.cpp` are both at 499/500 lines |
| engine / analysis / daemon / cli / plugins | Stubs (version string only). tree-sitter and Lua are not wired                                                                                               |
| Tooling                                    | Mature gate, guards and CI parity. No container, no multi-platform release, PR CI installs apt packages in every job                                         |
| Research                                   | [research.md](research.md): codegraph internals, dz integration contract, 30+ comparable projects, agent-UX lessons, benchmark method                        |

Read [research.md](research.md) before slices 10, 11, 13 and 21.

## Slices

| #   | Slice                                                                | Owner agent                 | Model                        | Depends on         |
| --- | -------------------------------------------------------------------- | --------------------------- | ---------------------------- | ------------------ |
| 01  | [ADRs + spec amendments](01-adrs-and-spec.md)                        | architect → docs-dev        | opus                         | —                  |
| 02  | [graph-lite CSR base + delta](02-graph-lite-csr-storage.md)          | graph-lite-dev              | opus                         | 01                 |
| 03  | [graph-lite format v2, mmap, fuzz](03-graph-lite-format-v2.md)       | graph-lite-dev              | opus                         | 02                 |
| 04  | [graph-lite snapshots/batches ABI](04-graph-lite-concurrency-abi.md) | graph-lite-dev              | opus                         | 02                 |
| 05  | [graph-lite algorithms](05-graph-lite-algorithms.md)                 | graph-lite-dev              | opus                         | 02, 04             |
| 06  | [Vendored deps + grammar pipeline](06-vendored-deps.md)              | engine-dev                  | fable                        | 01                 |
| 07  | [Runtime core: memory/RAII/concurrency/text](07-runtime-core.md)     | engine-dev                  | opus                         | 01, 06             |
| 08  | [Walk, ignore, watch, debounce, settle](08-workspace-walk-watch.md)  | engine-dev                  | opus                         | 07                 |
| 09  | [Parsing + FileFacts](09-parsing-extraction.md)                      | analysis-dev                | opus                         | 06–08              |
| 10  | [Resolution + graph materialization](10-resolution-graph.md)         | analysis-dev                | opus                         | 04, 09             |
| 11  | [Symbol index, search, ranking](11-symbol-index-search.md)           | analysis-dev                | opus                         | 05, 09, 10         |
| 12  | [Engine cache, warm start, overlays](12-engine-cache.md)             | engine-dev                  | opus                         | 03, 08, 09, 11     |
| 13  | [MCP server](13-mcp-server.md)                                       | engine-dev                  | opus                         | 10–12              |
| 14  | [CLI](14-cli.md)                                                     | engine-dev                  | fable                        | 12, 13             |
| 15  | [LSP surface](15-lsp-surface.md)                                     | engine-dev                  | opus                         | 09–11              |
| 16  | [Daemon, shim, multi-project](16-daemon-shim.md)                     | engine-dev                  | opus                         | 12, 13, 15         |
| 17  | [Plugin system (Lua 5.4)](17-plugin-system.md)                       | engine-dev + plugins-dev    | opus                         | 06, 07, 09         |
| 18  | [Deep languages (11 + Go/Elixir/C#/PHP)](18-languages-deep.md)       | plugins-dev                 | fable (opus for C++/Rust/TS) | 09, 10, 17         |
| 19  | [Breadth languages (45+ at T1+tags)](19-languages-breadth.md)        | plugins-dev                 | fable                        | 06, 09, 17         |
| 20  | [Tier 3 type engine](20-tier3-types.md)                              | analysis-dev                | opus                         | 10, 17, 18 D1      |
| 21  | [Agent power features + integrations](21-agent-power-features.md)    | analysis-dev + engine-dev   | opus                         | 05, 10, 11, 13, 14 |
| 22  | [QA strategy + harnesses](22-qa-strategy.md)                         | engine-dev + all            | opus                         | runs alongside     |
| 23  | [Perf targets + benchmarks](23-perf-benchmarks.md)                   | engine-dev + graph-lite-dev | fable                        | 06, 07             |
| 24  | [CI fast/cheap, releases, GHCR](24-ci-release-packaging.md)          | engine-dev                  | fable                        | 07, 14             |
| 25  | [Dev experience + `.claude/` cleanup](25-devex-agent-config.md)      | engine-dev + docs-dev       | fable                        | 07                 |
| 26  | [dz cutover](26-dz-cutover.md)                                       | (dz repo agents)            | opus                         | 13, 14, 16, 22, 24 |

Model guidance: **opus** for correctness-critical design and concurrency
(storage, formats, ABI, resolution, daemon, type engine). **fable** for breadth
and mechanical volume (grammars, plugins, CI, docs). Reviewers stay opus.

## Milestones (GitHub milestones; each one ends shippable)

| M   | Name                    | Slices                                             | Exit                                                                                                        |
| --- | ----------------------- | -------------------------------------------------- | ----------------------------------------------------------------------------------------------------------- |
| M0  | Ground                  | 01, 06, 07, 25, 24 (CI speed half), 23 harness     | ADRs accepted; deps vendored; runtime core under ASan+TSan; PR CI ≤ 5 min                                   |
| M1  | graph-lite v2           | 02, 03, 04, 05                                     | CSR + mmap v2 + snapshots/batches + algorithms; fuzzed; footprint targets met; graph-lite minor release tag |
| M2  | Index pipeline          | 08, 09, 10 (P1/P1.5), 11, 12; 18 D1; 19 first 15   | `ulsp init/sync/status` indexes the corpus within targets                                                   |
| M3  | Agent surface + dogfood | 13, 14, 16 runner mode; 21 F1–F3                   | This repo's `.mcp.json` uses `ulsp`; the explore dz-regex test passes; evals run                            |
| M4  | Editors + depth         | 15, 16 full, 17 distribution, 18 D2–D5, 19 all, 20 | LSP L1–L3 for the deep languages; 45+ breadth languages; soak green                                         |
| M5  | Parity + cutover        | 21 F4–F10, 22 gates, 23 targets, 24 release, 26    | v1.0.0 engine release + GHCR image; dz runs on ulsp in every lane; codegraph deleted from dz                |

Critical path: 01 → 07 → 09 → 10 → 11 → 12 → 13 → 26. graph-lite (02–05) runs
in parallel with 06–09. Breadth languages (19) and CI/devex (24, 25) parallelize
freely.

## PR batches (≤ 5 PRs/day per `docs/standards/pr-cadence.md`; one tracking issue per batch)

| Batch   | Slices                                                                                                                                      | Notes                                                                                      |
| ------- | ------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------ |
| B01     | 01                                                                                                                                          | ADRs + spec + doc staleness                                                                |
| B02     | 25 + 24 CI-speed half                                                                                                                       | dev loop, presets, ccache, CI image, `.claude`                                             |
| B03     | 06                                                                                                                                          | vendoring + license guard (large file count: split grammars into B03a/B03b if > 110 files) |
| B04     | 07                                                                                                                                          | runtime core                                                                               |
| B05–B08 | 02 · 03 · 04 · 05                                                                                                                           | one PR per graph-lite slice (each is an ABI or format door)                                |
| B09     | 08                                                                                                                                          | workspace                                                                                  |
| B10     | 09 + 18 D1 plugins                                                                                                                          | parsing proven on 4 languages                                                              |
| B11     | 10 + 11                                                                                                                                     | resolution + search (shared fixtures)                                                      |
| B12     | 12 + 14 core verbs                                                                                                                          | cache + init/sync/status                                                                   |
| B13     | 13 + 16 runner mode                                                                                                                         | MCP; dogfood switch                                                                        |
| B14+    | 15 · 16 daemon · 17 · 18 D2–D5 (one per wave) · 19 (≤ 10 languages per PR) · 20 · 21 (2–3 features per PR) · 22 harnesses · 23 · 24 release |                                                                                            |
| dz      | 26                                                                                                                                          | PRs in `developerz.ai`, counted against that repo's budget                                 |

## Done when

- Every slice is `complete` in [status.yml](status.yml) with PR evidence.
- `bin/check` is green, and so is `bin/check --deep` before each release (fuzz, corpus, SCIP accuracy, soak, sandbox).
- The 23 targets are met and published in `docs/engine/performance.md` with baselines.
- Evals: ulsp ≥ codegraph on answer quality and ≤ on tokens/task, against a grep baseline.
- v1.0.0 is released (5 platform targets, signed, SBOM, GHCR multi-arch); dz has fully cut over.

## Risks / open questions

| Risk                                                            | Mitigation                                                                                |
| --------------------------------------------------------------- | ----------------------------------------------------------------------------------------- |
| Tier 3 type engine is the most novel subsystem (spec §6.1)      | Kept off the critical path. Agents get value from T2+T4; T3 starts on Lua/TS only (20)    |
| Resolution quality vs codegraph's heuristics on messy real code | Candidate edges + SCIP-measured accuracy + weekly differential triage (22) before cutover |
| Grammar count inflates binary/compile time                      | Demand-paged `.rodata`, size guard, `dev-lite` preset, cached grammar objects             |
| Static musl build performance (malloc)                          | mimalloc linked; benchmark musl vs glibc in 23 before choosing the release libc           |
| graph-lite format/ABI doors                                     | One ADR each (0006–0008); pre-release, so v1 is replaced outright                         |
| Git history features need native git reading                    | Deferred ADR (21 F13); user-piped input until then; no subprocess                         |
| dz text-format coupling                                         | Golden + regex test against dz's own regexes; shadow mode before any flip (26)            |
| Agents not calling the tool                                     | Hooks + `alwaysLoad` + measured adoption in evals (21, 22)                                |
| Cadence: ~30+ PRs total                                         | Batches above; ≤ 5/day; one merge at a time                                               |
| `CLAUDE.md:218` one-PR-per-slice wording conflicts with cadence | Reconciled in 25                                                                          |

## Changes made while planning (outside the plan dir, at the user's direct request)

- `.claude/settings.json`: removed the PostToolUse clang-format `hooks` block (it
  failed on clang-format 22). `.claude/README.md` row updated. The root-cause fix
  (`scripts/format.ts:27` should probe `clang-format-18`) is planned in 25.
