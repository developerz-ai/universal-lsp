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
| Binary + grammars                          | ≤ 100 MB, static, single file (ADR 0011 cap, ratchet down)      | 281 MB extracted (vendored Node)   |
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

What runs today:

- **Macro**: `.github/workflows/perf.yml` builds the `perf` preset (`ulsp` +
  `engine_settle_bench`), runs `bench/index_bench.ts --json` on the pinned corpus and
  compares with `bench/baselines/<corpus>.json` through `scripts/perf/gate.ts` (per-metric
  value, tolerance, direction; a regression or a missing metric fails, an improvement past
  the tolerance asks for a re-pin). On main and nightly; on a PR only when it touches the
  gate itself (`bench/**`, `scripts/perf/**`, the workflow). The JSON and the table are the
  run's artifact and summary.
- **Deterministic counters**: `engine_memory_test` pins heap bytes per warm-start phase and
  per checkpoint (allocation counting, polyglot fixture); `engine_read_model_test` pins
  that an edit's checkpoint rewrites the read-model columns' touched segments, not the
  columns.
- **Binary size**: `scripts/lint/binary-size.ts` reads the cap from
  [ADR 0011](../architecture/decisions/0011-vendored-dependency-set.md) (100 MB: 52
  grammars' parse tables are ~68 MB of demand-paged `.rodata`; RSS does not grow with
  them) and checks the stripped release binary in `release.yml`. In `bin/check` it checks
  only that the ADR still states a readable cap.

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

Known gaps as of that PR (the next section closes the first and narrows the rest):

- `index.ulix` (read model + resolutions + search, 213 MB here) was rewritten per
  checkpoint.
- Memory was far from the 150 MB / 1M LOC target: graph, resolver and materializer maps,
  facts in heap.
- The cache grew (VIEW, RESOLVE and SEARCH beside the facts and the graph).
- A compaction of the read model is O(N) on the committer, at most once per 25%
  garbage; edits that do not change topology produce none.

## Measured: committer memory, incremental checkpoint, cache size (2026-12-07)

`perf/gates-memory`. Before = origin/main `2bcf8af`, after = this branch; both the
`release` preset with tests on (gcc, mimalloc), same box, same hour, one after the
other. Box: 16 cores, shared and **heavily loaded (load average 35–60 during the
runs)**: every time below is a trend at best; sizes and resident memory are what this
change is about and are stable. `bun run bench/index_bench.ts <corpus> --ulsp … --json`,
plus `engine_settle_bench` for the in-process rows; corpora copied to scratch, caches in
a scratch `XDG_CACHE_HOME`.

| Metric                                            | developerz.ai before | developerz.ai after          | ripgrep before  | ripgrep after  | this repo before¹ | this repo after¹ | Target            | codegraph (dz, [research](../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)) |
| ------------------------------------------------- | -------------------- | ---------------------------- | --------------- | -------------- | ----------------- | ---------------- | ----------------- | ----------------------------------------------------------------------------------------------- |
| source (tracked bytes)                            | 560 MB               | 560 MB                       | 3.0 MB          | 3.0 MB         | 432 MB            | 432 MB           |                   |                                                                                                 |
| cold `init`                                       | 73.3 s², 2.40 GB     | 28.5 s², 2.11 GB             | 2.31 s², 177 MB | 0.34 s, 186 MB | 8.1 s, 301 MB     | 6.0 s, 257 MB    | 1M LOC ≤ 8 s      | 598 s (19k files)                                                                               |
| cache size                                        | 638 MB (1.14×)       | **459 MB (0.82×)**           | 7.9 MB          | **5.7 MB**     | 25.0 MB           | **18.5 MB**      | ≤ 0.5× source     | 305 MB at 1.1k files                                                                            |
| checkpoint bytes, 1-file body edit                | 213 MB index.ulix    | **10 MB index + 43 MB pack** | —               | —              | —                 | —                | —                 | —                                                                                               |
| CLI `sync` after a 1-file edit, peak RSS          | 1.93 GB              | **1.34 GB**                  | 89 MB           | 108 MB         | 163 MB            | **135 MB**       | —                 | —                                                                                               |
| no-op `sync`                                      | 245 ms²              | 129 ms²                      | 93 ms²          | 11 ms          | 73 ms             | 115 ms²          | ≤ 200 ms          | 4.8 s                                                                                           |
| warm CLI `search`, peak RSS                       | 586 ms², 721 MB      | 467 ms², **601 MB**          | 93 ms², 51 MB   | 13 ms, 75 MB   | 94 ms, 100 MB     | 100 ms, 94 MB    | ≤ 250 ms          | first explore 7.9 s                                                                             |
| live committer anon RSS (`engine_settle_bench`)   | 838 MB               | **724 MB**                   | —               | 11 MB          | —                 | —                | ≤ 150 MB / 1M LOC | 288 MB + 50 MB watchdog                                                                         |
| committer peak RSS (restore + saves + checkpoint) | 1.90 GB              | **1.33 GB**                  | —               | —              | —                 | —                | —                 | —                                                                                               |
| answers-only anon RSS                             | 244 MB               | 244 MB                       | —               | 3.7 MB         | —                 | —                | —                 | —                                                                                               |
| committer restore (background)                    | 3.87 s               | **1.46 s**                   | —               | 13 ms          | —                 | —                | —                 | mount 6.1 s                                                                                     |
| single save → settled p50 / p99 (daemon)          | 9.3 / 380 ms         | 4.0 / 139 ms                 | —               | 8.6 / 42 ms    | —                 | —                | ≤ 20 / ≤ 100 ms   | 0.3–4 s                                                                                         |

¹ `tests/plugins/haskell` removed from the copy: a release build segfaults parsing it on
main too ([#95](https://github.com/developerz-ai/universal-lsp/issues/95)).
² Taken while other builds shared the box; the same metric varied ±2× between runs.
The settle rows for developerz.ai are the quieter back-to-back runs; the macro rows'
own run showed 723 MB live anon and a 717 ms p99 under load average 60.

Heap at the committer's peak (heaptrack, `engine_settle_bench`, developerz.ai, peak
consumers by owner):

| Holder                                                         | Before   | After    | Change                                                                                     |
| -------------------------------------------------------------- | -------- | -------- | ------------------------------------------------------------------------------------------ |
| checkpoint transient (whole-index copy, sections, resolutions) | 498 MB   | 27 MB    | sections stream into the pack; RESOLVE encoded file by file (`ResolutionEncoder`)          |
| search index rebuild for the checkpoint                        | 53 MB    | 138 MB³  | unchanged work; now the peak's largest transient                                           |
| materializer: per-file edge maps + edge→owner map              | 225 MB   | 107 MB   | the edge→owner map is gone: an edge's owner is its `from` node's file, its key the graph's |
| graph-lite property columns                                    | 38 MB    | ≈ 0      | `provenance = resolved`, the default, is not stored                                        |
| resolver (names, reverse index, records, resolutions)          | ≈ 260 MB | ≈ 260 MB | not touched                                                                                |
| facts decoded in heap                                          | 210 MB   | 210 MB   | not touched (on disk: 182 → 83 MB, varint + delta columns)                                 |
| **heap at peak**                                               | 1.38 GB  | 0.89 GB  |                                                                                            |

³ Attributed to the pool task that builds it; before, part of it sat under the checkpoint.

What moved it:

- **Packs** (`engine/cache/pack_store`): VIEW, SEARCH and RESOLVE live in append-only,
  content-addressed pack files; a column is one chunk per copy-on-write segment. A
  checkpoint writes only chunks no pack holds and keeps RESOLVE / SEARCH without
  re-encoding when they cannot have changed. The price: dead chunks until a pack is
  more than half dead (cache growth 87 MB over 6 edit checkpoints on developerz.ai).
- **Streaming writes** (`AtomicWriter`): no whole-file buffer, no section copies.
- **Smaller encodings**: facts and RESOLVE columns as zigzag deltas + LEB128
  (`column_codec.hpp`); identical chunks stored once; the graph file stops storing the
  default provenance (241 → 196 MB).
- **`malloc_trim` after restore and checkpoint** (`core::release_free_heap`), so a
  long-lived process does not keep its transient peak resident (glibc builds).

Still open — the targets this does not reach, and their levers:

- **Live memory 724 MB vs ≤ 150 MB / 1M LOC.** Facts in heap (210 MB: lazy, per-file
  decode from the mapped segments instead of decoding every file at load), the
  resolver's per-file maps (≈ 260 MB: sorted arrays instead of map-of-vectors), the
  per-file edge maps (107 MB: 32-byte keys).
- **Cache 0.82× vs ≤ 0.5×.** The graph file is 196 MB of 459 (graph-lite's v2 footprint,
  ~85 B/entity against its ≤ 32 B/node, ≤ 48 B/edge target); SEARCH is 43 MB and
  rebuilt per change. Small repositories pay fixed overhead (ripgrep: 1.9×).
- **SEARCH is rewritten per checkpoint** (43 MB here): a delta over the saved postings
  would make it O(change) like the rest.
