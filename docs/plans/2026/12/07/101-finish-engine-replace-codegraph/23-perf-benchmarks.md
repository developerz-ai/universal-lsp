# 23 — Performance: targets, corpus, benchmarks, regression gates

> Part of [overview.md](overview.md). Depends on: 06 (google-benchmark), 07 (`bench` preset). Grows with every slice.
> Owner agent: `engine-dev` + `graph-lite-dev` (own benches). Area: `bench/`, `graph-lite/bench/`, `tests/corpus/`, `docs/engine/performance.md`.

## Targets (4-core reference box; pinned in `docs/engine/performance.md`, amended into spec §13 by 01)

| Metric                                     | Target                                                          | codegraph today (dz evidence)      |
| ------------------------------------------ | --------------------------------------------------------------- | ---------------------------------- |
| Full index, 1M LOC mixed, warm page cache  | ≤ 8 s (stretch 5 s)                                             | 598 s for 19k files                |
| Warm restart → first answer                | ≤ 250 ms                                                        | mount 6.1 s, first explore 7.9 s   |
| No-op sync                                 | ≤ 200 ms                                                        | 4.8 s                              |
| Single save → settled (excluding debounce) | p50 ≤ 20 ms, p99 ≤ 100 ms                                       | 0.3–4 s                            |
| `explore` end-to-end                       | p99 ≤ 300 ms                                                    | p50 ~26 s fleet (includes sync)    |
| `relations` / `impact` depth 5             | p99 ≤ 50 ms                                                     | —                                  |
| Symbol search, 1M symbols                  | exact ≤ 0.5 ms, fuzzy p99 ≤ 5 ms                                | —                                  |
| Daemon anon RSS per 1M-LOC workspace       | ≤ 150 MB                                                        | 288 MB + 50 MB watchdog per root   |
| On-disk index                              | ≤ 0.5× source size                                              | 305 MB at 1.1k files; ~3.8 KB/node |
| Binary + grammars                          | ≤ 60 MB, static, single file                                    | 281 MB extracted (vendored Node)   |
| graph-lite bulk build / BFS / PageRank     | ≥ 20M edges/s/thread; ≥ 150M edges/s/core; 1M/5M 20 it ≤ 300 ms | —                                  |
| graph-lite footprint                       | ≤ 32 B/node, ≤ 48 B/edge                                        | 623 / 166 today                    |

## Corpus (`tests/corpus/manifest.json`: URL + commit + sha256 tarball; fetched by CI/dev script only, never at runtime)

TypeScript compiler `src/`, VS Code (large TS), django, fastapi, tokio, ripgrep,
a Linux `drivers/` slice plus the full kernel (scale, nightly only), rails,
kubernetes (Go), a Kotlin/Swift mid-size repo, and this repo. These are the
repos others publish numbers on (research.md §benchmarks).

## Harness

| Kind                                                   | Tool                                                                                                                                   | Gate                                                         |
| ------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------ |
| Micro (graph-lite kernels, search, position, interner) | google-benchmark, plus **instruction counts via `valgrind --tool=cachegrind`**. Instruction counts are deterministic on shared runners | **PR gate ±3%** on affected benches only                     |
| Deterministic counters                                 | B/node, B/edge, allocation counts, peak anon RSS under a fixed seed                                                                    | **PR gate ±2%**                                              |
| Macro (index corpus, query mix replay)                 | `ulsp bench` + a Bun runner, `hyperfine`-style repetitions                                                                             | Nightly trend, alert at ±10%, never a PR gate (runner noise) |
| Profiles                                               | `perf record` / flamegraph script, `heaptrack` for RSS                                                                                 | On demand: `bin/dev profile <bench>`                         |

Baselines: `bench/baselines/*.json`, changed only in a PR that explains why (the
same rule as `docs/graph-lite/benchmark.md`).

## Optimization backlog (pull in only on a measured hotspot)

PGO + LTO release builds · `-march=x86-64-v3` multiversioned hot kernels (ifunc) ·
huge pages for the base CSR mapping (`MADV_HUGEPAGE`) · prefetch in BFS frontier
expansion · SIMD UTF-8 validation/transcode · io_uring when cold I/O wait > 30%
of index wall time.

## Done when

- Every target has a bench that reports it; PR gates are live for the micro and
  counter benches; the nightly dashboard (a JSON artifact plus a markdown summary
  in the run) shows trends.
