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

## Measured: indexer, developerz.ai (2026-12-07)

`bun run bench/index_bench.ts <corpus> --ulsp build/prof/ulsp --settle-bench
build/prof/tests/engine/index/engine_settle_bench --edit <file> --query <name>`
(clang -O2 `release` preset with tests on; the corpus copied to scratch, cache in a
scratch `XDG_CACHE_HOME`, `--no-marker`). Box: 16 cores, shared and loaded (load
average 15–28 during the runs) — not the 4-core reference box; treat as a trend.
Corpus: developerz.ai, 22.6k indexed files, 365k symbols. Before = `feat/indexer-cache-cli`
(#70), after = `perf/indexer-incremental`, same box, same hour.

| Metric                                    | Before                  | After                                                               | Target            |
| ----------------------------------------- | ----------------------- | ------------------------------------------------------------------- | ----------------- |
| cold `init`                               | 17.4 s, 3.1 GB RSS      | 11.6 s, 3.3 GB RSS                                                  | 1M LOC ≤ 8 s      |
| no-op `sync`                              | 120 ms                  | 100 ms                                                              | ≤ 200 ms          |
| warm CLI `search` / `symbol`              | 3.07 s / 3.21 s, 2.0 GB | 180 ms / 190 ms, 0.74 GB RSS                                        | ≤ 250 ms          |
| warm CLI `relations` / `impact`           | 2.19 s / 2.20 s         | 180 ms / 190 ms                                                     | ≤ 250 ms          |
| warm in-process open + answers            | 2.58 s                  | 159 ms (anon 244 MB)                                                | ≤ 250 ms          |
| single save → settled (daemon), p50 / p99 | 430 ms / 4.25 s         | 4.0 ms / 73 ms                                                      | ≤ 20 / ≤ 100 ms   |
| CLI `sync` after a 1-file edit            | 6.9 s, 3.6 GB           | 3.8 s, 2.9 GB (graph load ≈ 1.3 s)                                  | —                 |
| checkpoint bytes per 1-file edit          | 395 MB                  | 10 KB facts + 213 MB index.ulix (+197 MB graph if topology changed) | —                 |
| cache size                                | 395 MB                  | 594 MB                                                              | ≤ 0.5× source     |
| live committer anon RSS                   | 3.8 GB (peak)           | 1.9 GB                                                              | ≤ 150 MB / 1M LOC |

What moved it:

- **Warm answers never load the graph.** The read model is persisted (VIEW) and mapped
  zero-copy; the search postings persist (SEARCH). graph-lite v1 load (~1.3–1.6 s) now
  happens only when a process integrates a change — the _graph share_ of the edit
  `sync`; v2 (#64, mmap) removes it.
- **Incremental read model.** Copy-on-write columns, append + tombstone rows, adjacency
  rewritten only where it changed: a save costs O(change), not O(symbols).
- **Persisted resolution.** RESOLVE restores the resolver and materializer; a change
  re-resolves its dependents only, never the workspace (`engine_incremental_test`).
  A daemon restores in the background (`prepare_live`, ~3 s here, graph load included).
- **Incremental checkpoint.** Facts in append-only segments; the graph file kept when
  the graph did not change.
- **One copy of the facts.** The resolver shares the records' `FileFacts`.

Known gaps, not hidden:

- `index.ulix` (read model + resolutions + search, 213 MB here) is still rewritten per
  checkpoint; a segment-level delta of the copy-on-write columns is the next step.
- Memory is far from the 150 MB / 1M LOC target: a live committer holds the graph-lite
  graph (v1, ~620 B/node, ~170 B/edge), the resolver's and materializer's maps and the
  facts in heap. Answers-only processes hold 244 MB anon (facts). Zero-copy facts and
  graph-lite v2 are the levers.
- The cache grew (VIEW, RESOLVE and SEARCH beside the facts and the graph).
- A compaction of the read model is O(N) on the committer, at most once per 25%
  garbage; edits that do not change topology produce none.
- Deterministic allocation budgets per warm-start phase are pinned by
  `engine_memory_test` (polyglot fixture).
