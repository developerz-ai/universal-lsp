# Performance targets

Numeric targets for spec §13. Pinned 2026-12-07 by
[plan 101, slice 23](../plans/2026/12/07/101-finish-engine-replace-codegraph/23-perf-benchmarks.md).

- **Reference box**: 4 cores. Every published number states its box, corpus SHA and
  baseline beside it.
- A target changes only in a PR that says why. Baselines live in
  `bench/baselines/*.json`, same rule as [graph-lite's benchmark](../graph-lite/benchmark.md).
- The codegraph column is dz fleet evidence as of 2026-12-07, the comparison point
  for the cutover — not a target.

| Metric                                     | Target                                                          | codegraph (dz evidence)            |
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
| graph-lite footprint                       | ≤ 32 B/node, ≤ 48 B/edge                                        | 623 / 166 (graph-lite today)       |

## Gates

| Kind                                                          | Gate                                          |
| ------------------------------------------------------------- | --------------------------------------------- |
| Micro benches (instruction counts)                            | PR gate ±3%, affected benches only            |
| Deterministic counters (B/node, allocs, peak RSS, fixed seed) | PR gate ±2%                                   |
| Macro (corpus index, query replay)                            | Nightly trend, alert at ±10%; never a PR gate |

When you add a bench for a target above, follow
[slice 23](../plans/2026/12/07/101-finish-engine-replace-codegraph/23-perf-benchmarks.md)
§Harness.
