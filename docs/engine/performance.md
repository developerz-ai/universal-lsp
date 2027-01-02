# Performance targets

Numeric targets for spec §13. Pinned 2026-12-07 by
[plan 101, slice 23](../plans/2026/12/07/101-finish-engine-replace-codegraph/23-perf-benchmarks.md).

- **Reference box**: 4 cores. Every published number states its box, corpus SHA and
  baseline beside it.
- A target changes only in a PR that says why. Baselines live in
  `bench/baselines/*.json`, same rule as [graph-lite's benchmark](../graph-lite/benchmark.md).
- The codegraph column is dz fleet evidence as of 2026-12-07, the comparison point
  for the cutover — not a target.
- These are the product's. A baseline may hold a looser one for its corpus on GitHub's slower kind of
  runner, and README's ceilings are those: django has 12 s a million lines and 40 ms a save,
  [with the reasons](#python-parameters-out-of-the-symbol-table-2026-12-12).

| Metric                                     | Target                                                          | codegraph (dz evidence)                       |
| ------------------------------------------ | --------------------------------------------------------------- | --------------------------------------------- |
| Full index, 1M LOC mixed, warm page cache  | ≤ 8 s (stretch 5 s)                                             | 598 s for 19k files                           |
| Warm restart → first answer                | ≤ 250 ms                                                        | mount 6.1 s, first explore 7.9 s              |
| No-op sync                                 | ≤ 200 ms                                                        | 4.8 s                                         |
| Single save → settled (excluding debounce) | p50 ≤ 20 ms, p99 ≤ 100 ms                                       | 0.3–4 s                                       |
| `explore` end-to-end                       | p99 ≤ 300 ms                                                    | p50 ~26 s fleet (includes sync)               |
| `relations` / `impact` depth 5             | p99 ≤ 50 ms                                                     | —                                             |
| Symbol search, 1M symbols                  | exact ≤ 0.5 ms, fuzzy p99 ≤ 5 ms                                | —                                             |
| Daemon anon RSS per 1M-LOC workspace       | ≤ 150 MB                                                        | 288 MB + 50 MB watchdog per root              |
| On-disk index                              | ≤ 0.5× source size                                              | 305 MB at 1.1k files; ~3.8 KB/node            |
| Binary + grammars                          | ≤ 100 MB, static, single file (ADR 0011 cap, ratchet down)      | 281 MB extracted (vendored Node)              |
| graph-lite bulk build / BFS / PageRank     | ≥ 20M edges/s/thread; ≥ 150M edges/s/core; 1M/5M 20 it ≤ 300 ms | —                                             |
| graph-lite footprint                       | ≤ 32 B/node, ≤ 48 B/edge                                        | — ([95% of both](../graph-lite/benchmark.md)) |

## Gates

| Kind                                                          | Gate                                                                               |
| ------------------------------------------------------------- | ---------------------------------------------------------------------------------- |
| Micro benches (instruction counts)                            | PR gate ±3%, affected benches only                                                 |
| Deterministic counters (B/node, allocs, peak RSS, fixed seed) | PR gate ±2%                                                                        |
| Macro (corpus index, query replay)                            | Release trend, alert at ±10%; a PR gate only for a PR that touches the gate itself |

When you add a bench for a target above, follow
[slice 23](../plans/2026/12/07/101-finish-engine-replace-codegraph/23-perf-benchmarks.md)
§Harness.

What runs today:

- **Macro**: `.github/workflows/perf.yml` builds the `perf` preset (`ulsp` +
  `engine_settle_bench`), runs `bench/index_bench.ts --json` on the pinned corpora
  (ripgrep, ~59k LOC; django, ~0.5M LOC) and compares with
  `bench/baselines/<corpus>.json` through `scripts/perf/gate.ts` (per-metric value,
  tolerance, direction; a regression or a missing metric fails, an improvement past the
  tolerance asks for a re-pin). A metric may carry its spec `target` from the table
  above: past it the gate fails however small the drift (`off target`), so tolerances
  cannot walk a met target back out of reach. `indexed_kloc` is the lines of the files
  the index parsed; `live_anon_mb_per_mloc` divides the committer's anonymous RSS by it —
  the unit of the memory target. At every engine release; on a PR only when it touches the
  gate itself (`bench/index_bench.ts`, `scripts/perf/gate.ts`, the two baselines, the bench sources
  `tests/engine/index/settle_bench.cpp`, `tests/engine/mcp/mcp_bench.cpp` and
  `tests/analysis/search_bench.cpp`, the workflow). What measured nothing is no pass: a name the
  corpus does not have, a save that no settle took in, an index that is not whole, a time of 0. The
  JSON and the table are the run's artifact and summary. Hosted runners differ by up to 2.7 in speed, so under the table
  stands the median change of all wall-clock rows, and each red one against it; the verdicts go by
  the pins alone, and a wall-clock pin is the median of several runs: one alone is of the fast kind
  of runner or of the slow, and red or loose by luck.
- **Micro (PR gate)**: `.github/workflows/micro.yml` runs `scripts/perf/micro.ts`: each
  kernel of `tests/engine/perf/micro_kernels.cpp` (`position`: UTF-16 ↔ byte offsets;
  `interner`: the read model's string store; `search_build` / `search_query`: symbol
  search over 20k symbols; `types_python`: type inference over a 2k-line module;
  `load_<plugin>`, one for each official plugin: its rules and the queries an index run uses,
  as the first file of its language needs them) in its own
  `engine_micro_bench` process under
  `valgrind --tool=callgrind --toggle-collect='*micro_kernel_measured*'`, so only the
  measured frame counts. Instructions are pinned at ±3%, heap allocations (calls and bytes,
  counted by a replaced global allocator) at ±2%, in `bench/baselines/micro.json`; all of a
  `load_` kernel's at ±25%, room for a plugin to gain patterns and none for a slow one. The
  counts are exact run to run (`engine_micro_kernels_test` pins that every kernel is
  deterministic), so a count that moves either way fails: an improvement is re-pinned in the PR
  that made it (the failing log prints the block), and a regression fixed. One that pays for
  something is re-pinned too, with what it pays for in the baseline's `box`: `types_python` +7.2%
  in PR 418, where a loop's variable got a type and a value that others may change lost its
  certain edges. Counts
  belong to a compiler: the baseline names its toolchain and another is refused, not
  compared — run it where CI does, or `--record` for a local before/after. On a PR it runs
  when the diff reaches a kernel's sources, and then only the kernels it reaches
  (`KERNEL_SOURCES`; a kernel found running a file that is not listed for it fails the run,
  `scripts/perf/measured-code.ts`); at every engine release, all of them. `bin/check` estimates the
  verdict before a push (`scripts/perf/micro-estimate.ts`): it measures those kernels here at
  the merge base and now, and moves each pin by the same ratio.
  A kernel without a pin reads `no baseline` and fails, with the JSON block to commit.
- **Query cost (PR gate)**: `scripts/perf/query-growth.ts`, in `bin/check` and CI's release
  job. It runs `symbol`, `search`, `relations`, `impact` and `explore` on generated
  projects of 100 and 800 files under callgrind and bounds the instructions each further
  file adds at 40k. Measured 20k to 34k; the `symbol` of #150, 30 times slower on a large
  repository, 72k to 80k. The macro bench saw that one only after the merge. Nearly all of it is
  opening the index and comparing it with the disk. That an answer about tests decodes no file
  that has nothing to do with it is held in every suite, by `engine_steps_test` (`WalkSteps`).
- **What an answer costs (PR gate)**: `scripts/perf/answer-cost.ts`, in `bin/check` and CI's release
  job, some 20 s of it. The instructions of `impact Searcher`, `relations GlobSet` and
  `explore DecompressionMatcher` on ripgrep, on one thread, are within 10 % of
  `bench/baselines/answers.json`, or it fails; a count that moved, either way, is pinned again in the
  PR that says why. `ulsp impact` was 31 % slower in 1.5, and passed, for its time has room for 50 %.
  Here it is 14 % dearer (104.6 → 119.2 M, 1.4.0 and 1.5.1 as published), because one more file is
  parsed; two runs of one binary are within 0.1 %, and the generated projects above count the same
  in both versions. Not django, nor `explore Searcher` here: under callgrind they reach the eight
  seconds an answer has and are cut. Another compiler's counts are not compared; in CI that fails.
  The index of ripgrep is counted too and held within 5 %: four runs were within 0.05 %, by one thread
  and by four. By the clock one binary took 1,136, 1,368 and 2,042 ms for FastAPI on three runners, so
  the pin of `bin/qa smoke` on its time leaves room for 2.7 times, and only says that nothing is far off.
- **What the shipped binary costs (rehearsal)**: `scripts/perf/release-cost.ts`, the one count of a binary
  made by clang with musl: [our samples of each language, beside the last release](releasing.md#the-rehearsal).
- **Trend (release dashboard)**: after the macro bench, `scripts/perf/trend.ts` lays the
  run beside the last 14 successful runs at an engine tag (their `perf` artifacts, kept 90
  days): a table in the run summary, `⚠` and a workflow warning for a metric more than 10%
  from the history's median, and `<corpus>-trend.json` in the artifact. It never fails;
  the gate does.
- **Which target each metric reports** (`bench/index_bench.ts`): full index —
  `cold_init_ms_per_mloc`; warm restart → first answer — `warm_search_ms` (a whole CLI answer; `warm_open_ms` is the in-process open alone, before any query, so a bound on part of it);
  no-op sync — `noop_sync_ms`; single save — `settle_p50_ms` / `settle_p99_ms`; `explore`,
  `relations` / `impact` depth 5 — `explore_p99_ms`, `relations_p99_ms`, `impact_p99_ms`
  (`engine_mcp_bench`, through the tool handlers: best-of-5 replay latency, each call keeping
  the fastest of 5 runs, so a preempted call on a shared runner is not the p99, #348; the
  first pass's p99 is printed beside it, ungated — a cold first call is `warm_search_ms`'s;
  1,000 symbols for the two walks and 200 for `explore`, the first by the hash of their key, so
  an index with more symbols asks about nearly the same ones);
  symbol search at 1M —
  `search_exact_p99_ms`, `search_fuzzy_p99_ms` (`analysis_search_bench`, ripgrep cell);
  anon RSS — `live_anon_mb_per_mloc`; on-disk index — `cache_ratio`; binary —
  `binary_mb` (the stripped cap is `scripts/lint/binary-size.ts`); graph-lite rows —
  `graph-lite/bench/` ([benchmark.md](../graph-lite/benchmark.md)).
- **What a save costs (every PR)**: `engine_save_growth_test` runs the same edits in a
  generated workspace of 160 files and in one of 1,600, and counts: files parsed, resolved
  again and written anew, rows the next search indexes, bytes allocated. The first four must
  be equal; the bytes may grow by what a version copies per file. A step that starts to
  visit every file fails there. A Python project of 800 modules that all use one package, whose own
  modules import each other, has a row for each edit of that package that is news to nobody: an
  import, a function in the middle, a file that comes. What a host adds around the index — going live, checkpoints,
  the search — is `engine_save_bench <root> <body file> <export file> <exported name>`, by
  hand: it drives the `WorkspaceHost` a client talks to and prints CPU and wall per phase.
- **Deterministic counters**: `engine_memory_test` pins heap bytes per warm-start phase and
  per checkpoint (allocation counting, polyglot fixture); `engine_read_model_test` pins
  that an edit's checkpoint rewrites the read-model columns' touched segments, not the
  columns.
- **Binary size**: `scripts/lint/binary-size.ts` reads the cap from
  [ADR 0011](../architecture/decisions/0011-vendored-dependency-set.md) (100 MB: 53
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

- **No warm answer waits for the graph.** The read model is persisted (VIEW) and mapped
  zero-copy; the search postings persist (SEARCH). graph-lite v1 load (~1.3–1.6 s) now
  happens only behind the answers of a daemon that writes the cache, and in any other
  process when it integrates a change — the _graph share_ of the edit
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

Still open at the time — the next section closes the first two on developerz.ai:

- **Live memory 724 MB vs ≤ 150 MB / 1M LOC.** Facts in heap (210 MB: lazy, per-file
  decode from the mapped segments instead of decoding every file at load), the
  resolver's per-file maps (≈ 260 MB: sorted arrays instead of map-of-vectors), the
  per-file edge maps (107 MB: 32-byte keys).
- **Cache 0.82× vs ≤ 0.5×.** The graph file is 196 MB of 459 (graph-lite's v2 footprint,
  ~85 B/entity against its ≤ 32 B/node, ≤ 48 B/edge target); SEARCH is 43 MB and
  rebuilt per change. Small repositories pay fixed overhead (ripgrep: 1.9×).
- **SEARCH is rewritten per checkpoint** (43 MB here): a delta over the saved postings
  would make it O(change) like the rest.

## Measured: memory and cache targets (2026-12-08)

`perf/memory-cache-targets`. Before = origin/main `221812e`, after = this branch; both
the `perf` preset (gcc, mimalloc), `bun run bench/index_bench.ts … --runs 5`, same box,
same hour. Box: 16 cores, shared (load average 12–25): sizes and resident memory are what
this change is about and are stable; times are a trend. LOC = `indexed_kloc` (lines of
the files the index parsed).

| Metric                                   | developerz.ai before | after              | django before   | after               | ripgrep before | after              | Target            |
| ---------------------------------------- | -------------------- | ------------------ | --------------- | ------------------- | -------------- | ------------------ | ----------------- |
| indexed LOC                              | 4.75 M               | 4.75 M             | 491 k           | 491 k               | 59 k           | 59 k               |                   |
| source (tracked bytes)                   | 560 MB               | 560 MB             | 44 MB           | 44 MB               | 3.0 MB         | 3.0 MB             |                   |
| cache size                               | 471 MB (0.84×)       | **225 MB (0.40×)** | 66.9 MB (1.52×) | **32.5 MB (0.74×)** | 5.8 MB (1.92×) | **2.6 MB (0.87×)** | ≤ 0.5× source     |
| live committer anon RSS                  | 759 MB               | **574 MB**         | 113 MB          | **85 MB**           | 11.1 MB        | 8.9 MB             |                   |
| … per 1M LOC                             | 160 MB               | **121 MB**         | 231 MB          | **172 MB**          | 189 MB         | 151 MB             | ≤ 150 MB / 1M LOC |
| answers-only anon RSS                    | 270 MB               | 270 MB             | 37 MB           | 37 MB               | 4.1 MB         | 4.1 MB             |                   |
| committer restore (background)           | 1.46 s               | **0.78 s**         | 166 ms          | 92 ms               | 16 ms          | 9 ms               |                   |
| committer peak RSS (settle bench)        | 1.37 GB              | **1.16 GB**        | —               | —                   | —              | —                  |                   |
| cold `init` peak RSS                     | 2.22 GB              | **1.47 GB**        | 515 MB          | **390 MB**          | 181 MB         | 183 MB             |                   |
| CLI `sync` after a 1-file edit, peak RSS | 1.45 GB              | **1.11 GB**        | 341 MB          | 303 MB              | 111 MB         | 106 MB             |                   |
| CLI `sync` after a 1-file edit           | 3.22 s               | 2.20 s             | 520 ms          | 417 ms              | 145 ms         | 116 ms             |                   |
| cache growth over the edit syncs         | 87 MB                | 54 MB              | 13.3 MB         | 10.0 MB             | 0.77 MB        | 0.62 MB            |                   |
| single save → settled p50 / p99          | 21 / 160 ms          | 20 / 149 ms        | 23 / 63 ms      | 23 / 54 ms          | 8.2 / 54 ms    | 7.7 / 41 ms        | ≤ 20 / ≤ 100 ms   |
| daemon at rest after a cold index (anon) | 30.0 MiB             | **6.9 MiB**        | —               | —                   | —              | —                  |                   |

Where the committer's live heap went on developerz.ai (heaptrack, `engine_settle_bench`
stopped right after going live; 709 MB of heap before):

| Holder                                     | Before                  | After  | Change                                                                                     |
| ------------------------------------------ | ----------------------- | ------ | ------------------------------------------------------------------------------------------ |
| materializer per-file edge maps            | 106 MB                  | 0      | a file's edges are the out-edges of its nodes: read from graph-lite when a sync diffs them |
| graph-lite                                 | 35 MB + 197 MB file map | 88 MB  | one bulk build from the records and RESOLVE instead of a mapped file; no property column   |
| resolver name tables (by name, exports, …) | 93 MB                   | 39 MB  | sorted (name, row) arrays instead of a hash map of vectors per file                        |
| resolver reverse index + consulted names   | 53 MB + 13 MB           | 10 MB  | sorted file and name vectors instead of hash sets                                          |
| facts decoded in heap                      | 225 MB                  | 225 MB | not touched — the remaining lever (below)                                                  |

graph-lite's own fix: a batch that consumed reserved ids kept a buffer of one range per
consumed id for the graph's life (`IdRanges::without`, 36 MB of address space after the
bulk build; `graph_lite_store_bounds_test…ARemainingReservationHoldsOnlyItsRanges`).

What moved it:

- **No graph file in the cache** ([cache.md](cache.md)). The graph-lite graph is derived
  from the records' node ids and RESOLVE, so it is rebuilt in one bulk build (~0.3 s at
  2M edges) instead of being stored (197 MB on developerz.ai, 40-50% of every cache);
  META keeps the node end so ids are never reissued. RESOLVE drops the per-edge graph ids.
- **Provenance and candidate counts in the edge tag** (`analysis/graph/vocabulary.hpp`):
  graph-lite stored a 32-byte property record plus its key string per edge — 106 MB of
  the 197 MB graph file and a property column in the committer's heap.
- **Tighter encodings**: the VIEW's edges 12 → 8 bytes per direction; empty string
  references one byte; one-line ranges imply their end column; a reference's three flag
  bytes packed into one; BM25 postings as row gaps; RECORDS' node ids as deltas.
- **Compiled queries dropped at rest** ([daemon.md](daemon.md)): the 15–30 MiB a daemon
  kept after a cold index is back to ~7 MiB.

Targets, honestly:

- **≤ 150 MB / 1M LOC live: met on developerz.ai (121), not on django (172) nor ripgrep
  (151, where the process's fixed few MB dominate).** What remains above it is the facts
  decoded into the heap at load (≈ 55 MB / 1M LOC on both large corpora, every file's
  references included, though only a re-resolved file or a references query reads them).
  The lever is a design change: facts decoded per file on demand from the mapped
  segments, behind a handle every consumer (resolver, LSP, MCP tools) goes through.
- **≤ 0.5× source: met on developerz.ai (0.40×), not on django (0.74×) nor ripgrep
  (0.87×).** The cache costs ~47 B per indexed line on all three; developerz.ai's ratio
  is low because a third of its tracked bytes are JSON and assets. Halving it again
  means general-purpose compression of the facts and packs, a new vendored dependency
  (ADR 0011) — or not persisting SEARCH (26 MB) and RESOLVE (21 MB), trading warm-start
  latency for size.
- The gate pins both corpora's numbers (`bench/baselines/`) and every target a CI corpus
  meets as a `target` ceiling: no-op sync ≤ 200 ms, warm search / impact ≤ 250 ms, ripgrep's
  settle p50 ≤ 20 ms (p99 is not gated: runner noise), and ripgrep's 150 MB / 1M LOC (141 on
  the runner). django's memory and both corpora's cache ratios are pinned as regressions
  only — no corpus CI can fetch meets them yet; developerz.ai, which does, is private.

## Measured: warm start, single save, tool latency (2026-12-08)

`perf/engine-cache-finish` (PR 145). CI rows: `perf.yml` on the PR (run 48201349782)
against the baselines pinned by PR 111 — same runner image, same preset. developerz.ai
rows: this box (16 cores, shared, load average 30–150 during the runs: times are a trend),
`bench/index_bench.ts --mcp-bench …`, before = this branch before the change named.

| Metric                                 | django before (CI) | after (CI) | ripgrep before (CI) | after (CI)     | developerz.ai before | after                   | Target         |
| -------------------------------------- | ------------------ | ---------- | ------------------- | -------------- | -------------------- | ----------------------- | -------------- |
| single save → settled p50              | 25.75 ms           | **13.1**   | 8.36 ms             | **4.09**       | —                    | 9.6–16 ms               | ≤ 20 ms        |
| single save → settled p99              | —                  | 65.6 ms    | —                   | 42.9 ms        | —                    | 330–430 ms¹             | ≤ 100 ms       |
| warm CLI `search` (first answer, wall) | 106.8 ms           | 90.8       | 28.5 ms             | 18.7           | 742 ms (0.54 s CPU)  | **128 ms** (0.20 s CPU) | ≤ 250 ms       |
| warm in-process open (before a query)  | —                  | 12.9 ms    | —                   | 0.9 ms         | 670 ms               | **80 ms**               | ≤ 250 ms       |
| answers-only anon RSS                  | 37.0 MB            | **11.2**   | 4.0 MB              | 1.9            | 272 MB               | **60 MB**               |                |
| `relations` depth 5 p99 (tool handler) | —                  | 3.9 ms     | —                   | 0.19 ms        | 1083 ms              | **0.44**                | ≤ 50 ms        |
| `impact` depth 5 p99                   | —                  | 0.65 ms    | —                   | 0.32 ms        | 1790 ms              | **0.87**                | ≤ 50 ms        |
| `explore` p99                          | —                  | 26.8 ms    | —                   | 11.0 ms        | 1021 ms              | **54**                  | ≤ 300 ms       |
| full index per 1M LOC                  | 5970 ms            | 6137       | 9860 ms             | 7787           | —                    | 3569 ms                 | ≤ 8 s          |
| no-op sync                             | 85.1 ms            | 83.6       | 24.4 ms             | 18.1           | 301 ms               | 88.7 ms                 | ≤ 200 ms       |
| symbol search 1M, exact / fuzzy p99    | —                  | —          | —                   | 0.004 / 5.0 ms | —                    | —                       | ≤ 0.5 / ≤ 5 ms |
| live committer anon RSS per 1M LOC     | 169.7 MB           | 169.7      | 140.9 MB            | 141            | 119.5 MB             | 119.7                   | ≤ 150 MB       |

¹ 40 saves on a box at load average 30–150; the CI corpora's p99 meet the target.

What moved it:

- **Incremental reparse of saved files** (`indexer::RecentTrees`,
  [filesystem-changes.md](filesystem-changes.md)): an agent's save carries no edit,
  so the edit is recovered as the common prefix / suffix with the last parse's text and
  the tree reparses incrementally (`InteractiveTree`'s periodic full reparse is the
  safety net). django's `query.py`: parse 100M → 6M instructions, a save 276M → 180M.
- **Facts decoded on first use** ([cache.md](cache.md)): a warm start
  reads each facts entry's header only; references, imports and literals stay in the
  mapped segment until a consumer reads them. This was 60% of a warm `ulsp search` on
  developerz.ai and 210 MB of the answers-only heap.
- **Handles without hashing** (`engine/index/handles.hpp`): `#3fa9…` specs hashed every
  key per lookup (~170 ms at 373k symbols). The first 8 digits of each symbol's hash are a
  column of the symbol table now, written when the file is indexed and mapped from the
  cache: a lookup is a pass over 4 bytes per symbol, and which printed handles need more
  than 6 digits is one such pass per published version, never one per handle.
- **`relations` sort keys built once per node**, not per comparison (440 ms → 17 ms p99
  on django's hubs, measured under load).

Still open, honestly:

- **Fuzzy search at 1M symbols** measures 7.0 ms p99 on the runner against ≤ 5 ms: pinned
  as a regression bound, not a target (`analysis/search`). Since 1.3 a few words that nothing is
  called are asked as a question (3.5 ms before, and no answer); what has a name near it costs what it did.
- **Cache ≤ 0.5× source** on the CI corpora (django 0.74, ripgrep 0.87).

### Lazy resolver facts and packed checkpoints (2026-12-09)

Measured with the pinned corpora, `perf` preset and `bench/index_bench.ts --runs 1`
on a shared 16-core host. These measurements cover footprint. Concurrent builds
prevented a controlled wall-clock comparison.

| Corpus  | Live anonymous MB / 1M LOC | Cold cache MB | Cache / source MB |
| ------- | -------------------------: | ------------: | ----------------: |
| django  |                      140.5 |         18.98 |             0.431 |
| ripgrep |                      120.8 |          1.47 |             0.487 |

The resolver keeps declarations and inheritance references in memory and decodes
other references when it resolves their file. Packed adjacency stays mapped.
Independent compression frames hold cold facts, resolutions and search postings.
Both corpora meet the live memory target of 150 MB per million lines and the
cold cache target of 0.5× source size.

### Python parameters out of the symbol table (2026-12-12)

#159 made every Python parameter a definition: a symbol row, a graph node, search
postings and a resolver entry each. django declares about 44k, so its symbol rows went
from 46,217 to 90,367 and both memory targets were missed. Parameters are now
`FileFacts::params` (owner, name, span, keyword flag): keyword labels bind one through
`KeywordTarget`, and a read of a parameter is local. CI rows: `perf.yml` on
`perf/django-param-memory`, ubuntu-latest, perf preset.

| django (CI)                  | before #159 (674df53) | #159 (main e8e7ebc) |       after |    Target |
| ---------------------------- | --------------------: | ------------------: | ----------: | --------: |
| cache / source               |                 0.433 |               0.645 |   **0.451** |     ≤ 0.5 |
| live anon MB / 1M LOC        |                 140.3 |               197.6 |   **145.7** |     ≤ 150 |
| cold cache MB                |                 19.08 |               28.43 |       19.88 |           |
| cold init RSS MB             |                 217.8 |               285.3 |       228.1 |           |
| single save → settled p50 ms |                 18.92 |        22.69, 23.31 |   20.2–25.1 |     ≤ 30¹ |
| cold init ms / 1M LOC        |                       |         6,084–8,609 | 5,418–9,099 | ≤ 10,000² |

¹ The bench saves `django/db/models/query.py` (2,700 lines). Callgrind, instructions per
extraction of that file: 141M before Python type inference (53135e7), 193M after it
(674df53: the types pass re-runs over the whole file on every save), 212M with #159, 207M
now. The save is the extraction: on the runner p50 went from 7.5–14.8 ms to 18.9–22 ms with
674df53, before #159 landed. django's ceiling was 30 ms until type inference is incremental;
ripgrep keeps the 20 ms product target. 40 since 2026-12-24: one code read 19.4 and 25.7 ms on two
fast runners, and 32.2 and 32.7 on two slow ones.

² The change does not touch cold init: callgrind of `ulsp init` on django counts 63.389G
instructions before the review fixes and 63.407G after (+0.03%). The spread is the runner:
2,657 ms on an AWS us-east-1 runner and 4,465 ms on Azure westus2 for the same code. The old
8,000 target sat inside the metric's own ±50% band (9,205), so main's 0cb4c9e failed it at
8,609 on eastus2. 10,000 clears the slowest runner measured; the ±50% tolerance still
catches a real regression. 12,000 since 2026-12-24: 6,256 and 7,030 on two fast runners, 9,839 and
10,572 on two slow ones. Part of that is work, not the runner: 1.0 takes 1.46 times the
instructions of 0.7.0 on django ([below](#measured-a-cold-index-2026-12-24)).

## Measured: lazy loading, startup and idle memory (2026-12-14)

What a process pays before it has anything to parse. `bench` preset (`build/bench/ulsp`),
this box (8 cores, shared, load average 11–13 during the runs: wall times are a trend, the
instruction counts are exact). Wall times are 15 fresh processes each, spawn included,
median (minimum); the before and after binaries were run alternately, twice. Instructions
are `valgrind --tool=callgrind` on one process.

| Metric                                                  | Before              | After             | Change        |
| ------------------------------------------------------- | ------------------- | ----------------- | ------------- |
| MCP runner, spawn → `initialize` reply                  | 21.7–27.7 ms (18.0) | **7.9 ms (5.3)**  | −14 to −20 ms |
| MCP runner, instructions before the first read of stdin | 54.99 M             | **4.29 M**        | −92%          |
| MCP runner, anon RSS after `initialize`                 | 8.6 MB (20.9 total) | **4.6 MB** (13.3) | −4.0 MB       |
| LSP runner, spawn → `initialize` reply                  | 24.4–27.3 ms (18.7) | 28.1 ms (20.8)    | none¹         |
| process floor (`ulsp --version`)                        | 6.9 ms (3.5)        | —                 |               |
| fresh-process CLI `search`, 60 files, 1 language        | 37.4–40.9 ms (25.4) | 39.0 ms (28.9)    | none²         |
| fresh-process CLI `search`, 60 files, 15 languages      | 40.8–45.3 ms (26.4) | noise³            | none²         |
| serving runner after one answer, 1 language, anon RSS   | 16.7–16.9 MB        | 15.1–16.7 MB      | within noise  |
| serving runner after one answer, 15 languages, anon RSS | 17.6–18.2 MB        | 16.1–16.4 MB      | within noise  |

¹ The LSP `initialize` reply names a tier per language (`lsp::Service::tiers`), which
reads every language's rules. ² A CLI verb opens an index, and opening one needs the
registry (`cli::Session::options`). ³ 48.7–85.7 ms across the two runs, beside another
agent's test suite; the before rows are the usable ones.

The workspaces: `tests/analysis/fixtures/<language>/sample.*`, 60 copies of the Python one
against 4 copies each of 15 languages. One language and fifteen cost the same to within
1–1.5 MB: a language's queries compile when its first file is parsed
(`parse::Language::queries`) and its grammar's parse tables are demand-paged `.rodata`, so
a registered language that no file uses holds no compiled state. Both were already so.

What moved it:

- **The language registry is built by the first workspace that loads**
  (`session::languages`, `HostOptions::registry == nullptr`), not by the process that
  hosts it. `LanguageRegistry::builtin()` then ran every official plugin's Lua — parse, run in
  a fresh sandbox each, schema validation, rule compilation — and was 50.7 M of the 55.0 M
  instructions a runner executed before reading its first request. A daemon nobody has
  opened a workspace in, and an MCP session that has only shaken hands, never build it;
  going to rest drops compiled queries only when it was built (`session::drop_queries`).
  Guard: `engine_lazy_languages_test`.

Where a warm fresh-process `search` goes (this repository's `engine analysis graph-lite
tests scripts docs plugins`, 1,617 files, 20,674 symbols, 7.8 MB cache; 144.2 M
instructions before, 67 ms wall under load):

| Part                                                               | Instructions | Share |
| ------------------------------------------------------------------ | -----------: | ----: |
| `LanguageRegistry::builtin()` (all official plugins)               |       50.7 M | 35.1% |
| search index decode on the first search (trigram, BM25, prefix)    |       46.7 M | 32.4% |
| `CheckpointReader::load` (records, facts headers, view adoption)   |       20.9 M | 14.5% |
| — of it, the eager checksums (`verify_packs` + the index sections) |        5.6 M |  3.9% |
| reconcile (stat walk, config, git layout)                          |        6.6 M |  4.5% |

Inside the plugin load: Lua parsing 13.8 M, running the chunk and reading its tables
back 12 M, schema validation 8–11 M, a fresh sandboxed state per plugin 7.8 M, rule
compilation 2.7 M. About 0.9 M per plugin, whichever languages the repository holds.

Looked at and left alone, with the reason:

- **Checksums stay eager.** Verifying every pack before a byte is trusted is 3.9% of a
  warm query and what makes a corrupt cache a rebuild instead of a wrong answer
  ([cache.md](cache.md)); a lazy check would move that failure into the middle of an
  answer.
- **The warm open already defers what the format lets it**: columns and adjacency are
  adopted from the mapping, facts bodies and resolutions decode on first use, the search
  index on the first search.
- **Workspace state is already per-request and evicted**: a host reads nothing until its
  first request, and is evicted after the grace period or over the memory budget
  ([daemon.md](daemon.md), "Resource footprint").
- **`analysis::grammars()`** calls 63 entry points that each return a constant pointer:
  not measurable.

### One plugin per language used (2026-12-16)

The 35% above was paid for every plugin when a repository uses one to ten. Now the build
loads them and writes a table of what a process must know of a language it does not parse
(`analysis/official_languages.hpp`,
[ADR 0021](../architecture/decisions/0021-official-plugins-load-on-first-use.md)), and a
plugin is loaded when its language's rules are first read. A process that answers from a
warm cache loads none. main at e43d020 against this change, both `bench` preset, same box,
other builds running (load 15–19): instructions are callgrind's, the least of 5 runs (3
for the runners); wall time is the least of 40 processes, spawn included; allocations are
memcheck's totals.

| Metric                                                   |  Before |       After | Change |
| -------------------------------------------------------- | ------: | ----------: | -----: |
| warm CLI `search`, this repository, instructions         | 179.9 M | **123.6 M** |   −31% |
| — wall, least                                            | 59.7 ms | **45.7 ms** |        |
| — heap blocks allocated                                  |  93,726 |  **43,348** |   −54% |
| — peak RSS                                               | 31.5 MB | **30.1 MB** |        |
| warm CLI `search`, 60 Python files, instructions         |  64.0 M |   **7.6 M** |   −88% |
| — wall, least                                            | 35.8 ms | **14.9 ms** |        |
| — heap blocks allocated                                  |  52,411 |   **2,040** |   −96% |
| — peak RSS                                               | 17.4 MB | **16.2 MB** |        |
| LSP runner, start to `initialize` answered, instructions |  62.2 M |   **5.3 M** |   −91% |
| MCP runner, start to `initialize` answered, instructions |   4.3 M |       4.3 M |   none |

Every language's extractor version is the same before and after (`ulsp doctor` of both
binaries compared), so no cache is extracted again. Guards: `engine_lazy_languages_test`
counts plugin loads, `plugins_language_table_test` holds the table and the versions
against the plugins.

## Measured: deeper extraction back inside the cache and memory targets (2026-12-15)

#287 extracts more: Python class attributes are definitions (django: 46,223 → 58,454
symbol rows), Go, Java and Rust get Tier 3 types, Rust gets impl and trait members. Every
row costs disk (VIEW columns, strings, search postings, facts) and committer memory, and
the indexer gate failed on five metrics. No fact was dropped to get them back; what
changed is how the same facts are held. `perf` preset, this box (8 cores, shared, other
builds running: only sizes and anonymous memory are comparable, wall times are not),
`bench/index_bench.ts` as `perf.yml` runs it, main (56fa470) / #287 before / after:

| Metric                          |  main | #287 before |     after | Pinned (CI) | Bound        |
| ------------------------------- | ----: | ----------: | --------: | ----------: | ------------ |
| django `cache_mb`               | 19.84 |       22.19 | **20.27** |       19.88 | ±5%: ≤ 20.87 |
| django `cache_ratio`            | 0.450 |       0.503 | **0.460** |       0.451 | ≤ 0.5        |
| django `live_anon_mb_per_mloc`  | 147.6 |       162.2 | **141.6** |       145.7 | ≤ 150        |
| django `live_anon_mb`           |  72.4 |        79.6 |  **69.5** |        71.5 |              |
| ripgrep `cache_ratio`           | 0.489 |       0.504 | **0.463** |       0.487 | ≤ 0.5        |
| ripgrep `cache_mb`              |  1.48 |        1.53 |  **1.40** |        1.47 |              |
| ripgrep `answers_anon_mb`       |   2.1 |         2.3 |   **2.1** |         1.9 | ±20%: ≤ 2.28 |
| ripgrep `live_anon_mb_per_mloc` | 119.1 |       120.4 | **107.1** |       120.8 | ≤ 150        |

CI read the failing five as 22.33 MB, 0.507, 161.3, 0.504 and 2.3: this box tracks the
runner to within 1% on sizes and 0.5–1.5% high on django's live memory.

Where the growth was (django; the cache's section table and PACKS
index summed per section, and `heaptrack` of `engine_settle_bench` stopped at the
`live_anon` sample):

- **Disk, +2.35 MB**: 12,231 more rows at ~110 bytes of VIEW columns each (+1.35 MB),
  their strings (+0.44 MB), SEARCH (+0.30 MB), FACTS (+0.30 MB).
- **Committer heap, 70.5 → 76.7 MB**: every part that is per definition — the resolver's
  string pool and name tables, the materializer's node maps, the graph, the decoded
  surfaces.
- **ripgrep `answers_anon_mb`** is not per corpus at all: +0.25 MB on a one-file
  workspace. The built-in type rules of every language were built for good when the
  registry hashed them into the extractor versions (134 KB → 233 KB of heap with Go, Java
  and Rust; a `NodeRule` is 22 strings).

What changed:

| Change                                                                                                      | django disk | django live heap |
| ----------------------------------------------------------------------------------------------------------- | ----------: | ---------------: |
| VIEW has no body and signature hash columns: a FACTS entry's digests hold them; the symbol diff reads those |    −0.94 MB |                  |
| index.ulix's FILES, RECORDS and KEYWORD_TARGETS are cold blocks (every path twice, a content hash twice)    |    −0.66 MB |                  |
| cold blocks at Zstandard level 3 instead of 1 (FACTS −2.7%, SEARCH + RESOLVE −4.4%)                         |    −0.31 MB |                  |
| `analysis::StringPool`: bytes behind a length in chunks + a set of ids, not a `std::string` and a map entry |             |          −4.1 MB |
| `resolve::QualifiedNames`: a name's one definition inline in the table, a heap block only for more          |             |          −1.6 MB |
| `graph::Materializer`: symbol key hashes as a column beside `defs`, the map built for the file being synced |             |          −2.1 MB |
| `resolve::ResolvedEdge`: 16 bytes, not 20 (the candidate count is 16 bits, the edge tag's own limit)        |             |          −1.1 MB |
| built-in type rules held as saved bytes, built per language on its first file                               |             |  −0.2 MB (fixed) |

`ulix_format` became 19: older caches rebuild. Guards: `engine_cache_test`
(`AFirstCheckpointStaysWithinItsSizeBudget` re-pinned down to the measured sizes,
`TheFileTableAndRecordsAreStoredAsColdBlocks`,
`ASymbolDiffAfterAWarmStartReadsTheHashesFromTheFilesDigests`), `analysis_symbol_key_test`
(`StringPool.AStringCostsItsBytesAndABoundedOverhead`), `analysis_types_solver_test`
(`TypeRulesStorage…`: the registry builds no language's rules), and `static_assert`s on
`NameEntry`, `NameEntries` and `ResolvedEdge`.

Zstandard levels on django's blocks, one thread: FACTS (2,346 frames, 11.9 MB raw) 6.07 MB
at level 1, 5.91 at 3, 5.78 at 5, 5.75 at 9, 5.59 at 19 (8.5 s); SEARCH + RESOLVE 3.21 /
3.06 / 2.99 / 2.90 / 2.74 MB. Level 3 costs a tenth more time than 1; past it each 2%
costs three times as much, and SEARCH is re-encoded by every checkpoint.

The micro kernels do not move: `search_build` −0.03%, `search_query` +0.24%,
`types_python` +0.04% instructions and +6 of 89,023 allocations (local toolchain, before
and after).

Still open, by size on django's 20.3 MB:

- **Qualified names are stored whole** (1.64 MB of the 3.1 MB string blob): each is its
  parent's qualified name, the separator and its own name. Deriving them needs
  `SymbolTable::qualified_name` to return an owned string.
- **A dictionary for FACTS frames**: the per-file frames average 2.6 KB and share
  nothing; a trained 110 KB dictionary takes level 3 from 5.91 to 5.39 MB on django and
  costs more than it saves on ripgrep (0.41 → 0.45 MB with the dictionary).
- **`VIEW.node_id`** (8 bytes a row) equals `graph_ids[row_node[row]]`; dropping it from
  the file means rebuilding it in the heap on every open.

## Measured: the hot loops of a warm query, a save and a cold index (2026-12-16)

`perf` preset before (e43d020) and after, on this repository (1,889 files) and on
developerz.ai (24,316 files, 443,690 symbols). Instructions are callgrind's; wall and CPU
time are the least of 12 processes, the two binaries in turn, with other builds running
(load about 20), so read the ratio and not the number. Every query printed the same answer
before and after.

| Operation                                          |    Before |     After | Change | Wall, least  | CPU, least   |
| -------------------------------------------------- | --------: | --------: | -----: | ------------ | ------------ |
| warm CLI `search parse`, developerz.ai             | 2,788.5 M | 1,552.6 M |   −44% | 523 → 399 ms | 716 → 514 ms |
| warm CLI `relations parse`                         | 2,786.8 M | 1,296.4 M |   −53% | 529 → 354 ms | 732 → 491 ms |
| warm CLI `impact parse --depth 5`                  | 2,788.5 M | 1,298.8 M |   −53% |              |              |
| warm CLI `explore`                                 | 2,927.5 M | 1,690.2 M |   −42% | 610 → 454 ms | 785 → 557 ms |
| no-op `sync`                                       |   968.3 M |   458.7 M |   −53% | 169 → 143 ms | 302 → 234 ms |
| one save settled in a live index (12 saves less 2) |    70.9 M |    39.8 M |   −44% |              |              |
| cold `init`, this repository                       |   66.02 G |   64.03 G |    −3% |              |              |

What moved them:

- **Saved postings are checked once and kept as they are** (`search/posting_bytes.hpp`).
  Loading read every gap into an integer, and BM25 wrote it out again. Gaps of one or two
  bytes are now checked eight bytes at a time in a 64-bit word. The check is no looser: a
  gap longer than it needs to be, or a term saved twice, is now refused as well. Guard:
  `analysis_search_load_test`, against a byte-at-a-time decoder on damaged bytes.
- **A lookup by name loads the saved names only** (`SymbolSearch::saved_names`), not the
  trigrams and BM25, which `relations` and `impact` never ask. `explore` needs both
  and loads the search first.
- **A gitignore pattern is ruled out by its literal head and tail** before the glob matcher
  runs; a literal or `*.ext` never runs it. The walk and its matching were 81% of a no-op
  `sync`. Guard:
  `EngineGitignore.MatchesIsTheGlobForEveryShapeOfPattern`.
- **A save rewrites in-edges only of targets whose edges moved.** It used to filter the
  in-list of everything the saved file uses, and a test framework's `expect` has one entry
  per use in the workspace. Guard: `ReadModelTest.BothDirectionsAgreeAfterEveryEdit`.
- **A string chunk is not zeroed**: extraction makes a store per file and wrote 1 MiB of
  zeros into each.

Measured and not done:

- **SIMD with runtime dispatch.** No loop it fits is 10% of the operation around it. UTF-8,
  UTF-16 and line scanning are 0.0% of a cold index and of a warm query; the newline search
  is libc's `memchr`, vectorised already. XXH3 is 6% of the new `search` at its SSE2 baseline, so
  AVX2 would save about 3%. All of `TrigramIndex::all_of`, the posting intersection, is 11% of the
  `search_query` kernel. The published Linux binary is static musl, which has no ifunc, so
  `target_clones` is not available: dispatch would be ours to write and to test on every
  platform.
- **A graph-lite batch per index job.** In the cold index `graph_lite_add_edge` is 139,898
  calls and 153.9 M instructions (0.23%), `graph_lite_add_node` 29,180 calls and 19.1 M
  (0.03%). A batch cannot win back more than a part of 0.3%, and the materializer reads the
  graph between its writes.
- **Graph traversal.** The whole reverse walk of `impact --depth 5` is 1.9 M of its
  2,788 M instructions.

Where the rest goes: a cold index is 65% tree-sitter parsing and queries and 20% compiling
the queries; the new warm `search` is 20% Zstandard, 10% gitignore patterns and 9%
`QueryGraph::adopt`, which checks every edge; `FuzzyPattern::match` is 38% of the
`search_query` kernel.

## Measured: the search for uses no edge explains (2026-12-22)

`rename`, `edit_symbol` and every answer that says zero read the text of the indexed
files for the name ([ADR 0028](../architecture/decisions/0028-a-zero-is-checked-against-the-text.md)).
Only files of the symbol's own languages are read, on one thread, until the request's
deadline; a file is parsed only when the name is in it. Since the day after, an answer opens
only the files whose code may have the name
([below](#measured-explore-and-the-memory-of-more-edges-2026-12-23)); `rename` and
`edit_symbol` still read them all, which is what the numbers here are of.

The read alone (`mmap` and `std::string_view::find`, `-O3`, best of 5, 8 cores at load
average 31, so an upper bound):

| Files                   | Size    | Name                     | Time       |
| ----------------------- | ------- | ------------------------ | ---------- |
| django, 2,788 `.py`     | 17.4 MB | `get_queryset`, 252 hits | 95 ms      |
| django, 2,788 `.py`     | 17.4 MB | `email`, 1,329 hits      | 180 ms     |
| 20,000 TypeScript files | 140 MB  | a rare and a common name | 350–740 ms |

A whole `rename` preview over MCP, 40 symbols taken at random per language, on the `dev`
preset (`-O0`, assertions) at the same load. These are no targets: a release build has not
been measured. "Unproven" is how many of the 40 have a use no edge explains, which `apply`
refuses.

| Corpus   | Language | Unproven | p50    | max    |
| -------- | -------- | -------- | ------ | ------ |
| rack     | Ruby     | 7 of 40  | 245 ms | 3.9 s  |
| chi      | Go       | 23 of 40 | 260 ms | 1.5 s  |
| javapoet | Java     | 15 of 40 | 252 ms | 1.5 s  |
| hono     | TS       | 12 of 40 | 322 ms | 5.6 s  |
| ripgrep  | Rust     | 33 of 40 | 1.62 s | 4.4 s  |
| fmt      | C++ `.h` | 30 of 40 | 4.1 s  | 11.5 s |
| django   | Python   | 23 of 40 | 0.63 s | 18.6 s |

Read by hand, most of what is listed is a use the index does not record yet: a read of a package
variable, a field or a constant, a call through a trait or a template, code in a README.
Each one a plugin learns to record leaves the list. The slow ones are names a language
uses everywhere (`format`, `each`): the time goes to the files that have to be parsed.

`explore` lists guessed uses as "(uncertain)" and reads no file to settle them. While it
did, `QuerySet.filter` on django (2,600 uses, all but four guessed) took 14.2 s and
`Model.save` 9.7 s; without, 1.6 s and 1.1 s, same preset and load.

## Measured: the same name asked about again (2026-12-24)

An answer about a name with proven callers says what else may use it, so `explore` and
`relations` parse the files where only the syntax tells what a place means. Each question
parsed them again, and each save of any file did: 56 and 68 % of the processor time of the
two. What the syntax said of a place is now kept by the hash of the text
(`engine/index/read_places.hpp`), for every version of the index, so a question asked again
parses nothing and a save costs the parse of the saved file. The answers are the same: 67
symbols of 12 names here, each before and after a save, compared with the build before.

The trees are not kept. They take 20 to 60 times their text; `dev` preset, this repository,
2,944 files:

| Name                         | Files parsed | Their trees | What was asked of them |
| ---------------------------- | ------------ | ----------- | ---------------------- |
| `code_words`                 | 13           | 3.3 MiB     | 5 KiB                  |
| `search`                     | 88           | 25.0 MiB    | 92 KiB                 |
| `status`                     | 99           | 26.9 MiB    | 169 KiB                |
| `error`                      | 242          | 46.6 MiB    | 205 KiB                |
| eleven common names, at once |              | 182 MiB     | 857 KiB                |
| ten of a Rails repository    |              |             | 185 KiB                |

A text goes with the last version of the index that has it, so a file saved all day takes the
place of one text; undoing a save parses the file once more. The cap is 4 MiB, an eighth of it
for one text. A text with more places than that, one name a hundred thousand times in a generated
file, is parsed for each question as before and sends nothing else away.

`relations` over MCP on a release build, load 10 on 8 cores, the slowest symbol of the name:

| Name     | First look | After a save of another file, before | Now   |
| -------- | ---------- | ------------------------------------ | ----- |
| `record` | 540 ms     | 660 ms                               | 23 ms |
| `status` | 728 ms     | 734 ms                               | 29 ms |
| `error`  | 959 ms     | 1,158 ms                             | 37 ms |

Limits that remain:

- **The first look at a common name parses every file that writes it**: the column above. A new
  process starts with it again, and so does a reader that reopens its writer's cache.
- **`explore` gets to it in steps**, of 1 MiB since 1.3 (64 KiB when the table was made): the next
  call goes on where the last one stopped. `relations` of the symbol does it in one.
- **Without a parse `explore` of a common name is still two to three times what it was before it
  looked beside proven callers**: 36 ms against 14 for `record`. That is spread over the look
  at each file on disk (29 %), unpacking the facts of those that write the name (16 %) and the
  ranking (11 %).

## Measured: explore, and the memory of more edges (2026-12-23)

The zero check above and 60,000 more certain edges on django put several gated rows over their
limits. Latency as CI's runner reads it (`perf.yml`, before and after); size and memory with the
same command on one development machine, which reads the base within 1% of CI.

| Metric                         | before | after | Bound   |
| ------------------------------ | -----: | ----: | ------- |
| django `explore_p99_ms`        | 393.55 | 60.93 | ≤ 80.4  |
| django `impact_p99_ms`         |    2.9 |  1.02 | ≤ 1.95  |
| ripgrep `explore_p99_ms`       |    165 | 15.79 | ≤ 33    |
| django `live_anon_mb_per_mloc` |  164.9 |   147 | ≤ 150   |
| django `cache_mb`              |  21.09 | 19.01 | ≤ 20.87 |
| ripgrep `cache_ratio`          |  0.587 | 0.490 | ≤ 0.5   |
| ripgrep `answers_anon_mb`      |    1.6 |   1.5 | ≤ 1.56  |

Where the time went, and what was done:

- **Files opened to find that they do not have a name.** A file's facts carry a filter of the
  words of its code, a byte a word (+1% of a cache). A file it rules out stays closed if a stat
  shows that it is still the file that was indexed: 2.1 µs a file with the inodes in memory,
  15 ms for django's 6,824 files. Once an answer, not once a search, since
  [2026-12-28](#measured-a-warm-answer-2026-12-28).
- **Files parsed to tell what a common word means there.** `explore` parses 64 KiB of them (1 MiB
  since 1.3, [below](#measured-a-first-explore-2026-12-27)) and says how many it left; `relations`
  has no such bound.
- **Every file's facts decoded to say that there is no test** (2026-12-25): of a project without one,
  `impact` cost 86k instructions a file and `explore` 93k, where a question about the tests had just
  been added. Whether a test is in a file stands beside its facts now, as the filter does, and the
  names are looked for in the files it leaves: 26k and 34k, the same at 8,000 files as at 800.
- **`impact` asked every definition of a file whether it is a class's constructor, for every
  subclass in the file**: 74% of the slowest call. Now once a file. A set of candidates is put
  back once a walk and not once a member.
- **The first question of a process compiled the queries of the whole extraction**, 410 million
  instructions, to find a file's scopes.

Where the memory went (`heaptrack` of `engine_settle_bench`, stopped at the `live_anon` sample):
the resolver's own copy of the edges (16 bytes each, now about 3 for most), two hash maps over
node ids that are dense, a view a string of a table that is mapped anyway, and two empty vectors
for each of nine name indexes a file.

Guards: `engine_steps_test` (`WalkSteps`), `engine_name_uses_test` (`NameWords`),
`engine_mcp_zero_test`, `analysis_packed_edges_test`, `engine_cache_test` (`DigestCodec`,
`AFirstCheckpointStaysWithinItsSizeBudget`), and the gate itself.

## Measured: one save on a large repository (2026-12-23)

The tag `v0.7.0` built here, and `f81dd4dc`, which has
[ADR 0032](../architecture/decisions/0032-whole-index-work-behind-answers.md), both `release`
builds of one compiler, on a private repository of 24,682 files (450,697 symbols, TypeScript
for the most part). The two took turns on 8 cores. **CPU of the whole process is what counts**;
wall time is an observation. A cell is the median of eight saves with the largest in brackets,
or a single run; the two turns stand side by side.

`engine_save_bench`, the host a client talks to, load 2.5 to 2.9:

| Phase                               | 0.7.0, CPU                   | After, CPU                           |
| ----------------------------------- | ---------------------------- | ------------------------------------ |
| body-only save                      | 69 (183) and 90 (168) ms     | 173 (1,670) and 80 (131) ms          |
| first search after a save           | 2,078 and 1,928 ms           | 247 and 149 ms                       |
| rename of an export, ~310 importers | 646 (1,558) and 634 (737) ms | **916 (1,226) and 1,013 (1,691) ms** |
| a file added or removed             | 566 (952) and 666 (1,178) ms | 113 (210) and 103 (209) ms           |
| save with a checkpoint due          | 4,488 and 4,125 ms           | 65 and 36 ms                         |
| the checkpoint, behind the answer   | 23 and 57 ms                 | 4,044 and 3,179 ms                   |

Through `ulsp serve --mcp --no-daemon`, each save followed by `settle`, load 3.9 to 6.5. In
the second turn files had changed since the process before, so the first answer waited for a
live index, in both versions:

| Phase                         | 0.7.0, CPU                     | After, CPU                       |
| ----------------------------- | ------------------------------ | -------------------------------- |
| first answer after the start  | 1,430 and 10,510 ms            | 4,140 and 10,960 ms              |
| first save, at once           | 6,890 and 150 ms               | 8,200 and 100 ms                 |
| body-only save                | 170 (540) and 80 (300) ms      | 320 (4,510) and 80 (240) ms      |
| first search after a save     | 2,070 and 2,350 ms             | 70 and 200 ms                    |
| rename of an export           | 650 (770) and 690 (1,530) ms   | 1,060 (1,650) and 850 (1,410) ms |
| a file added or removed       | 620 (1,150) and 700 (2,250) ms | 80 (310) and 40 (140) ms         |
| `partial` answers to `settle` | 0 and 0                        | 0 and 0                          |

The same through `452a273e` a day later, 20 saves a turn, load 1 to 5: a body-only save 180 and
180 → 60 and 40 ms, the first search after a save 2,210 and 2,430 → 30 and 20 ms, a file added or
removed 770 and 640 → 100 and 70 ms, 50 new files at once 370 and 310 → 480 and 610 ms.

Memory once live is 610 to 690 MB, against 570 to 630 MB; it is held from the load on, not
from the first save.

Against what was asked for:

- **A body-only edit under 0.5 s of CPU: met** by the median once a workspace is live, but no
  cheaper than in 0.7.0, and not by every save (below). Not met by the first save of a process.
- **An edit of an exported signature follows its dependents: met, and dearer than in 0.7.0**,
  by 1.2 to 1.6 times in the tables. Both versions resolve the same 359 files again, with the
  same references and candidates to within 1% (counted on the 6,981 files that can have a part
  in it). Two later steps cost the rest. Each candidate's file was asked for its language, which
  a name's entry now says by itself: in turns of 40 renames at load 13 to 18, 995 and 1,051 ms
  became 912 and 945, against 736 and 788 in 0.7.0. And the sets of candidates that a
  checkpoint stores once are put back for every node a commit touches, about 0.1 s here: the
  price of the smaller cache. About 40% of the resolving is `Lookup::walk_exports`, following
  re-exports (`index.ts`): a batch walks each name once and shares it, the next starts over.
- **`settle` answers `ok` inside its 8 s: met for a live workspace.** In an earlier run at load
  28 the save made right after the start was cut short once, and said so: `loading the code
  graph, then indexing 1 file`.

Of 32 body-only saves two were far above the rest, 1.7 s and 4.5 s of CPU. That is the size of
work behind an answer, a checkpoint for one, but neither was traced. In six earlier runs with
420 body-only saves a few took 100 to 650 ms, and no function stood out in the one profile
taken.

### Known limits

- **What needs a live index within seconds of a start waits for it.** Until
  [ADR 0034](../architecture/decisions/0034-a-change-starts-from-what-was-saved.md) that was 5.5 to
  22 s for 450,696 symbols: every file's definitions were read back first. Now a file is read when
  a change comes by it ([measured](#measured-one-changed-file-2026-12-25)). That holds for every
  language but C and C++, whose files are still read whole; of the others up to 1.4 only for
  JavaScript, TypeScript, Python, Ruby and Lua.
- **Nothing is loaded before somebody asks** (ADR 0015). An editor's folders load at
  `initialize`, where questions are sure to come. An MCP client lists the tools in every
  session, and most sessions never ask about most repositories: 600 MB and 7 s of CPU are not
  spent on a guess.
- **The first save of a process costs about 0.7 s more than the next**, live or not: 0.5 s
  compiled the language's queries, whatever the size of the repository
  ([since then the build analyzes them](#measured-the-first-file-of-a-language-2026-12-25)), and
  0.2 s builds the map of the read model's strings, which does grow with it.
- **Each version copies the list of files, and a file added or removed renumbers those sorted
  after it**: 40 to 130 bytes a file for each save, which `engine_save_growth_test` bounds.

## Measured: a cold index (2026-12-24)

`ulsp init` with an empty cache, the published 0.7.0 against `452a273e`, in turns, load 1 to 5.
Medians. Instructions are callgrind's, one run each: they do not depend on the machine's load.
The limit set for 1.0.0 was 1.5 times the CPU of 0.7.0.

| Repository            | Runs | Instructions   |          | User CPU      |          | Wall         | Peak memory      | Cache          |
| --------------------- | ---- | -------------- | -------- | ------------- | -------- | ------------ | ---------------- | -------------- |
| private, 24,682 files | 4    | not counted    |          | 242 → 301 s   | **1.24** | 74 → 90 s    | 1,451 → 1,295 MB | 159 → 141 MB   |
| ripgrep               | 15   | 7.2 → 10.7 G   | **1.49** | 2.67 → 3.92 s | **1.47** | 1.0 → 1.7 s  | 79 → 83 MB       | 1.45 → 1.48 MB |
| django                | 5    | 52.8 → 72.0 G  | **1.36** | 16 → 24 s     | **1.52** | 4.9 → 7.3 s  | 214 → 220 MB     | 20.7 → 19.4 MB |
| Penlight (Lua)        | 9    | 8.4 → 9.8 G    | **1.17** | 2.76 → 3.39 s | **1.23** | 1.5 → 1.4 s  | 45 → 45 MB       | 0.53 → 0.60 MB |
| gson (Java)           | 15   | 5.4 → 7.1 G    | **1.32** | 2.38 → 3.03 s | **1.27** | 0.8 → 1.3 s  | 59 → 60 MB       | 2.19 → 2.07 MB |
| this repository       | 5    | 71.0 → 106.5 G | **1.50** | 21 → 34 s     | **1.62** | 7.0 → 12.9 s | 227 → 260 MB     | 13.5 → 15.5 MB |

- **The limit is reached, and C++ can be well over it.** By instructions this repository, mostly
  C++, stands at the limit; Redis takes 1.61 times what it did. Four corpora counted again on
  2026-12-24 with one worker, 0.7.0 against `2ea1bb48`: fmt 12.0 → 17.1 G, 1.43; a
  C++ repository of 90,000 lines, 14.2 → 27.8 G, **1.97**; django 52.9 → 77.4 G, 1.46; zod
  22.0 → 27.0 G, 1.22. An earlier series of five gave django 21 → 26 s, 1.25.
- **On that repository it is the reading of the tree that stands out.** A file is parsed once, 10.7 G of
  the 27.8; the queries and the walks over the parsed tree take 8.0. For the whole, 94% of the
  definitions are found where it was 52%, and 2.7 times the certain edges are confirmed.
- **Count C++ with cachegrind (`--cache-sim=no`), not callgrind.** A file may take 10 s of
  processor time. Under callgrind fmt's largest take longer and are cut short: it counted 12.7 G
  of 17.7, and gave the 1.53 that stood here. The column above is callgrind's.
- **4 to 5% of it is the filter for names** and what the cache of format 31 works out before it
  writes: the price of an `explore` that leaves files closed, and of a smaller cache.
- **System time is left out.** It says more about the machine: one binary on one small
  repository took between 0.2 and 17 s of it. The next section says of what.
- **Some of it is more work done.** The graph of django has 49% more edges, and this repository's
  index has 20% more symbols.
- **Compiling the languages' queries was a fixed cost**, about 8 of 39 s of CPU on this
  repository, which has many languages, and nearly the same before
  ([gone since](#measured-the-first-file-of-a-language-2026-12-25)).

## Measured: large repositories (2026-12-24)

`ulsp init` with an empty cache, the release build of PR #406 with the purge delay set by
`MIMALLOC_PURGE_DELAY`, on a virtual machine of 8 cores that other builds kept at a load of 25 to
38: compare processor time. "Commit" is what runs on one thread after extraction: resolving, the
graph, the read model; "checkpoint" the encoding and writing after it. Shares are of samples taken
every 10 ms of processor time, at a delay of 100 ms.

| Repository        | Files  | Symbols | User CPU | a file  | Extraction | Commit | Checkpoint | Peak memory |
| ----------------- | ------ | ------- | -------- | ------- | ---------- | ------ | ---------- | ----------- |
| TypeScript, large | 13,263 | 209,295 | 138 s    | 10.4 ms | 89%        | 7.3%   | 2.2%       | 653 MB      |
| TypeScript, 1.7 × | 23,008 | 359,957 | 259 s    | 11.3 ms | 87%        | 8.3%   | 2.6%       | 1,215 MB    |

- **No phase outgrows the repository.** From the first row to the second there are 1.7 times the
  files and symbols, 1.8 times the samples in extraction, 2.1 in the commit and 2.2 in the
  checkpoint. Only following `export *` through barrel files went from next to nothing to 0.3%.
  Wall time is that processor time over the cores one gets.
- **Extraction is tree-sitter:** 26 to 27% of all samples parse and 34 to 35% walk queries, 9% for
  the injections query alone, which in TypeScript only a tagged template can match
  ([less since](#measured-what-reading-a-file-costs-2026-12-28)).
- **A quarter of the processor time was the allocator giving pages back.** mimalloc returns freed
  pages to the kernel after 10 ms; extraction asks for them again with the next file. Dropping a
  mapping interrupts every core the process runs on, and on a virtual machine an interrupted
  core may not be running: under strace a call took 0.5 ms at the median and 457 at most, 1,700
  of them for 2,800 files. `cli/allocator.cpp` makes it 100 ms.

| `ulsp init`, by purge delay               | 10 ms (before) | **100 ms**     | 1,000 ms   |
| ----------------------------------------- | -------------- | -------------- | ---------- |
| 2,798 files, medians of 5: system CPU     | 17.3 s         | **3.9 s**      | 1.8 s      |
| ... user CPU                              | 24.8 s         | **24.7 s**     | 25.4 s     |
| ... page faults                           | 80,917         | **58,188**     | 51,158     |
| ... peak memory                           | 163 MB         | **163 MB**     | 166 MB     |
| 23,008 files, one run each: user + system | 279 + 108 s    | **259 + 22 s** | 263 + 15 s |
| ... peak memory                           | 1,182 MB       | **1,215 MB**   | 1,233 MB   |

- **What the memory is.** At the end of extraction the larger one holds 480 MB, when nothing of
  that size exists but the decoded facts of every file; the commit adds the resolver, the graph
  and the read model, the checkpoint its sections, to 1,113 MB. The facts are on disk by then
  ([cache.md](cache.md#before-the-first-checkpoint)), and a record could read them from there as
  after a warm start. They do since 1.5
  ([below](#measured-what-reading-a-file-costs-2026-12-28)).

## Measured: the memory of who writes a member, and a command of its own (2026-12-24)

What answers have learned since c3525a72 (who writes a member, what may override a method, 16,000
more edges on django) took `live_anon_mb_per_mloc` from 146 to 155.7, past its target of 150. The live
heap of the committer, by what holds it: a sample of one allocation in 8 KiB at the `live_anon`
reading, good to 0.1 MB. "Before" is a build two commits short of c3525a72, which reads what every
run of perf.yml read until then, 71.7 to 71.9 MB.

| django, MB of live heap                         | before | with the new answers |   now |
| ----------------------------------------------- | -----: | -------------------: | ----: |
| Surfaces: what is held of each file's facts     |   19.7 |                 20.4 |  18.3 |
| Edges and nodes of the graph                    |   21.6 |                 22.5 |  22.5 |
| `ReverseNames`: the files that asked for a name |    3.7 |                  4.2 |   2.6 |
| `MemberWrites`: who writes a member             |      0 |                  1.1 |   0.8 |
| Everything else                                 |   27.0 |                 27.3 |  27.5 |
| **`live_anon_mb`**                              |   71.8 |                 76.4 |  72.2 |
| **`live_anon_mb_per_mloc`**                     |  146.2 |                155.7 | 147.2 |

- **A surface kept the names of the references it had left out**, and each definition's name beside
  the qualified one that ends in it.
- **It paid for the tables a file does not have**: 24 bytes for each empty column of its routes, its
  code spans and C++'s two of namespaces, 408 bytes a file. They are one pointer each now.
- **The two tables of names held a vector for each**, most of them with one file in it: 24 bytes and
  an allocation. The first rows now stand in the table's own 16 bytes (`ShortList`).

The facts and the packs in the cache are byte for byte the same (`index.ulix` is not even between two
runs of one binary, so it says nothing), and so are 800 answers about 200 symbols. A cold index takes
the processor time it took (12.56 s before, 12.63 s now, the median of five in turn), and so does a
save.

A command of its own, `ulsp relations Searcher` on ripgrep, took 78 ms, now 44 (`perf` preset, the
middle of three medians of 15 in turn). A `release` build took 11 before an answer told what else may
use a name that has proven callers, and 64 after. The import of a name in a file whose use of it the
answer lists is told by that use and parsed for no more, and Rust's scope query, 14 ms to compile,
waits until a place needs it. What is left is
[on the limits page](../analysis/known-limits.md#speed).

Guards: `FactsCodec.ASurfaceKeepsTheTextItNamesAndNoOther`, `ShortList`, `AnImportOfTheName`,
`LanguageRegistry.WhatOtherLanguageATextIsCompilesNoScopes`, and the gate itself.

## Measured: one changed file (2026-12-25)

What a process that has just started pays for a change, before and after
[ADR 0034](../architecture/decisions/0034-a-change-starts-from-what-was-saved.md): `6af38aa7` and
its successor, both `perf` builds, in turns on one copy of a TypeScript monorepo of 27,000 files.
The median of three, on 12 cores with a load of 6 to 11; CPU is user time.

| `ulsp sync`, or a question        | before: wall, CPU, memory | after: wall, CPU, memory |
| --------------------------------- | ------------------------- | ------------------------ |
| nothing changed                   | 0.13 s, 0.12 s, 37 MB     | 0.12 s, 0.13 s, 37 MB    |
| a comment in one file             | 8.53 s, 7.54 s, 975 MB    | 1.21 s, 0.98 s, 346 MB   |
| a function more in 48 files       | 9.06 s, 8.18 s, 1,007 MB  | 3.24 s, 3.04 s, 479 MB   |
| `explore` of a function just made | 2.34 s, 1.87 s, 285 MB    | 1.48 s, 1.29 s, 379 MB   |

The last row is not the same answer: before it was `status: ok` with twenty functions of other
names, now it is the function. With a load of 21 to 25 the four took 0.25, 11.75, 13.55 and 3.67 s
before, 0.19, 1.91, 5.81 and 2.62 s after.

**What an edit is matters more than its size.** 60 edits from that repository's history, one file
each, the first question after each: CPU 1.0 s in the median, 1.6 s for nine of ten, 5.0 s at most;
memory 328, 367 and 522 MB. With all of the ADR but its rule 5 the dearest of them took 50 s of
wall time and 1.4 GB: a field called `id` resolved every file again that has the word. What is still
dear is a name that some dozens of definitions have and some hundred files ask for (`links`,
`stored`: 3.5 and 4.7 s). A lookup looks through all of those, so one more is news to whoever asked.

**The bound of 256 files.** A file more costs about 20 ms of CPU (load 22):

| changed files | the question after, wall and CPU | memory | status    |
| ------------: | -------------------------------- | -----: | --------- |
|            10 | 2.7 and 1.7 s                    | 387 MB | `ok`      |
|           100 | 3.5 and 3.5 s                    | 460 MB | `ok`      |
|           256 | 5.4 and 5.6 s                    | 521 MB | `ok`      |
|           855 | 1.7 and 1.2 s                    | 349 MB | `partial` |

At 256 an answer is about as long in coming as an agent waits, and it is where the daemon draws the
line too. Past it 48 files at most are taken in, by the words of the question, and the answer is
`partial` with `ulsp settle` as the next command: one of the others may use what was found.

**That it is the same index.** After the 60 edits with a sync after each, after 24 files more were
deleted, renamed, added and put back, and after all of it was undone at once, every node and every
edge (3.4 million) was that of an index made from nothing.

Guards: `engine_one_change_test` (a cache between any two edits, against a fresh index),
`analysis_crowded_names_test`, `analysis_saved_files_test`, and
`SaveGrowth.ACommandThatTakesInOneChangeReadsNoOtherFile`, which counts the bytes a file more costs.

## Measured: the first file of a language (2026-12-25)

`ulsp init --no-marker` on a repository of one small file with an empty cache: user and system CPU
in ms, the best of three, on a box at a load of 45 (#433). One `perf` build, linked with the table
of `parse/analyzed_queries` and with an empty one. The last columns are the instructions of the
Micro gate's `load_` kernel, in millions.

| Language    | Before | After | Kernel before | After |
| ----------- | ------ | ----- | ------------- | ----- |
| Swift       | 462    | 20    | 4,251         | 12.8  |
| Elixir      | 177    | 13    | 1,430         | 6.4   |
| C++         | 166    | 14    | 1,208         | 9.9   |
| Ruby        | 158    | 16    | 1,582         | 11.7  |
| TypeScript  | 117    | 15    | 1,678         | 22.0  |
| C#          | 106    | 18    | 1,076         | 18.3  |
| Kotlin      | 104    | 13    | —             | 11.2  |
| PHP         | 94     | 16    | —             | 19.4  |
| Rust        | 50     | 15    | 1,224         | 14.8  |
| Python      | 49     | 15    | 542           | 9.9   |
| a text file | 9      | 12    | —             | —     |

- **It was one thing.** Compiling a query is parsing it, 0.4 ms for all of Swift's, and tree-sitter's
  analysis of it, 515 ms: a simulated parse for each node of a pattern that has children, to learn
  which of them can fail. For 97 of the 260 in Swift's queries it runs into its own limit, 256
  rounds, and concludes nothing. No single pattern was to blame, and none is written another way.
- **The build does it now**, for every query of the official plugins, and a process reads the result
  (32 KB in the binary): 11 ms for the queries of all 53 languages, where it was 2.5 s
  ([ADR 0021](../architecture/decisions/0021-official-plugins-load-on-first-use.md)).
- **A cold index of this repository, which has many languages**, took 24.3 s of CPU and takes 20.5,
  one run of each.
- **What still pays**: the first file of an installed plugin's language, and a structural search,
  whose pattern nobody knows before.
- **What is left** of the 22 M for TypeScript: half looks up node names in the grammar, one after
  the other, and a fifth loads the plugin. 7 ms in all.

Guards: `AnalyzedQueries` (each query a process compiles is in the table), `LanguageLoadSteps` (a
process uses what is there), and the `load_` kernels.

## Measured: all that nothing uses, and what `affected` looks up (2026-12-25)

`map` with `mode: unreferenced` took 212 s on a Rails application of 16,000 files, past its
deadline of 8 s, and said "0 definitions". The same shape made up: 4,000 Ruby files, 24,973 methods
and classes that no edge reaches, among them 2,666 called `perform`. Processor time, one run each on
a loaded machine:

| Build           | Files | Before                                        | After                 |
| --------------- | ----- | --------------------------------------------- | --------------------- |
| `dev` (`-O0`)   | 1,000 | 20 s for the search, without a deadline       | 0.8 s, the whole verb |
| `dev` (`-O0`)   | 4,000 | not measured                                  | 3.9 s, 148 MB         |
| release (1.2.0) | 4,000 | stopped after 45 s, with 3.8 GB and no answer | not measured          |

Two things took it. Each definition of a name was judged for every other symbol of that name, which
looked it up among all of them: the cube of 2,666. Now a place that is proven to mean one definition
is judged for the symbols that have to do with it (`engine/src/index/asked_name.hpp`). And when the
time was up, each symbol had its own set of the files that were not read, all of them the same
(`engine/src/index/scan_misses.hpp`).

`affected`, for a change of `engine/src/index/query_graph.cpp` here (every one of 1,260 test files):
14.3 s before, 4.7 s after, `-O0`. Four fifths went into which other definitions may be the same C++
function, looked for anew at each function the walk came by (`engine/src/index/same_name.hpp`).

`relations` on a method used everywhere is the search for its name: 87 to 89% in two profiles, more
than half of all of it the parsing of files where only the syntax tells what a place means. The walk
and the text of the answer are the rest. With files changed since the last sync that search opened
every file of the language. Now it opens the changed ones and those that may have the name: 113
instead of 3,675 for a rare one, 24 files pending.

The growth of the first three is held by step counts in `engine_steps_test` (`ManyUnused`,
`WalkSteps.FunctionsOfOneNameAreLookedForOnce`).

## Measured: a first `explore` (2026-12-27)

1.3 made the first `explore` of a process slower (0.5 to 0.7 s in the middle of 22 projects). It says
of the symbols asked about who else may use their names, and may parse 1 MiB for that where 1.2 stopped
at 64 KiB: twice, for who depends on them and for their uses, and 256 KiB more for their tests. Half to
four fifths of the instructions went into those parses.

Median of 9 new processes, a GitHub runner with 4 processors; instructions are of all threads:

| `explore`                                |  1.2.0 |  1.3.0 | before |    now | instructions  |
| ---------------------------------------- | -----: | -----: | -----: | -----: | ------------- |
| django, how `QuerySet.filter` builds SQL | 0.28 s | 0.53 s | 0.53 s | 0.29 s | 4.46 → 2.12 G |
| django, `QuerySet.filter`                | 0.23 s | 0.32 s | 0.31 s | 0.22 s | 2.56 → 1.75 G |
| neovim, how the LSP client attaches      | 0.09 s | 0.47 s | 0.49 s | 0.18 s | 4.71 → 1.57 G |
| neovim, `nvim_buf_set_lines`             | 0.04 s | 0.18 s | 0.19 s | 0.18 s | 1.80 → 1.69 G |
| swift-nio, how a scheduled task runs     | 0.21 s | 0.48 s | 1.51 s | 0.47 s | 5.20 → 2.50 G |
| swift-nio, `ByteBuffer.writeInteger`     | 0.14 s | 0.08 s | 0.16 s | 0.11 s | 1.06 → 0.62 G |
| symfony, how the router matches          | 0.33 s | 0.66 s | 0.64 s | 0.59 s | 4.94 → 4.45 G |
| symfony, `HttpKernel.handle`             | 0.27 s | 0.47 s | 0.46 s | 0.36 s | 3.57 → 2.64 G |

"Before" and "now" are built on the runner, the releases are the published binaries. The code of 1.3.0
built there takes three times as long on Swift as the published one (1.6 s for the first question), so
of swift-nio only "before" and "now" compare. Over MCP, about 40 questions each
asked of a running daemon for the first time, median: django 136 → 118 ms, neovim 115 → 48,
swift-nio 294 → 123, symfony 258 → 181.

What it was, and what was done:

- **Most of the files were parsed to be told that a name stands in a comment**: 48 of the 77 for the
  django question. The extraction has the tree of each file in its hands, so now it writes down where
  the comments and strings are (`analysis/extract/prose.hpp`), which makes an index 1.8 % larger. A
  place in one is not asked of a tree, and neither is a variable of PHP. Such a place is charged to the
  budget all the same, as its parse would be, so an answer looks at the files it did and says of the
  same ones that it did not.
- **The files with a use were decoded twice**, for the search and for the list: 184 of the 239 of a
  django method. They are decoded once, ahead, on several threads.

The answers are the same: 166 questions of the four projects, compared to the byte with the build before.
Fourteen differ, each in what the summary and the last lines say of the source shown, which was wrong
when that source had been left out.

Guards: `engine_steps_test` (`ExploreSteps.WhatAnAnswerParsesHasABound`, which a larger budget fails,
and `TheFilesOfItsUsersAreDecodedOnce`), `engine_name_uses_test` (`NameProse`: every word of every
plugin's samples, by the index and by the tree; `NothingIsParsedForWhatACommentSays`).

Limits that remain, and what was tried:

- **django alone is back at 1.2.0.** neovim and symfony still take 1.3 to 4.5 times as long. What is
  left is parsing code: 35 files for `nvim_buf_set_lines`, where a query for the languages in a Lua
  string is much of it, and 44 for the router question even without the files of `match`.
- **A word of the language is a word of the code.** 98 of 132 files of symfony are parsed for a method
  `match`, which PHP 8 has as a keyword. Left out of the filter (`analysis/extract/code_words.hpp`) the
  router question took 0.46 s instead of 0.59, but the filter then said of a file with
  `t.operator bool()` that it does not have that name: a use was lost. It wants a rule that knows which
  words a name can have.
- **Rust has no such map.** Its strings name what is in scope, so only its comments would be in it, and
  ripgrep's index went over its size limit (0.505 of the source, 0.5 allowed).
- **The parses that are left run on one thread.** Files opened ahead of a budget were for nothing
  wherever a name ended inside a batch: twice the instructions for the swift-nio question.

## Measured: all that nothing uses in a large repository (2026-12-27)

`map` with `mode: unreferenced` took 1.2 s on Kubernetes and 40 s on VS Code, which has fewer files. A
profile of each (release build, one thread, 4-core runner) says why. The time goes with neither the
files nor the symbols, but with the definitions that no edge reaches: the text of the repository is
searched for the name of each. Kubernetes has 564, for Go's tables tell most of its uses. VS Code has
20,773, and each is some common word in another file, where only the syntax tells what it means.

| Project        | No edge reaches | Unused of them | Of the time: parsing again | Else                                           |
| -------------- | --------------: | -------------: | -------------------------: | ---------------------------------------------- |
| kubernetes     |             564 |            409 |             (1.2 s in all) |                                                |
| home-assistant |          17,692 |          2,711 |                       13 % | 42 %: judging a name at definitions of others  |
| vscode         |          20,773 |          2,636 |                       61 % | 10 %: accessors, that TypeScript does not have |
| godot          |          21,686 |          4,063 |                       74 % |                                                |
| spark          |          16,709 |          1,075 |                       70 % | 12 %: which definitions are one symbol         |
| flutter        |          58,208 |          4,368 |                       79 % |                                                |

What changed, each without a change to the answer but the second:

- **The files are judged on all cores** (`engine/src/index/file_judge.hpp`), some hundreds at a time,
  the longest first, and put together in their order. In windows of 32 the threads waited for the one
  that had the longest file: two did 1.4 times the work of one. What is known of each symbol is made
  on all of them too.
- **A getter is a property in Kotlin alone.** `x.size` in TSX was a use of TypeScript's `getSize()`,
  and each such file was read for it, its facts kept in memory until the answer was out.
- **Who is related is looked for from below** (`AskedName::relatives`). From a base down there are more
  types than the 256 a walk goes, so each method of a name was judged at every other definition of
  the name: 10.8 of 11 million judgements on home-assistant. Who calls the base is asked once for all that
  override it (`engine/src/index/through_bases.hpp`).
- **A script is searched for templates only where a name stands in one** (`SyntaxText::covering`): a
  sixth of the time on VS Code.

`map --mode unreferenced --json`, release builds of the commit before and after, by turns in one run on
a runner with 4 threads on 2 cores (EPYC 7763); the median of three:

| Project |            Time |    Peak memory |  Processor time |
| ------- | --------------: | -------------: | --------------: |
| vscode  | 50.0 s → 19.4 s | 1217 → 847 MiB | 48.6 s → 67.9 s |
| bun     | 45.7 s → 20.3 s | 1204 → 844 MiB | 42.1 s → 59.3 s |
| spark   | 32.0 s → 15.2 s |  320 → 383 MiB | 31.6 s → 53.8 s |
| godot   |  19.7 s → 9.3 s |  281 → 300 MiB | 19.6 s → 31.9 s |

The processor time is higher because two threads share a core there. A runner with newer cores (Xeon
6973P) took 11.3 s for VS Code, 8.5 s for Spark and 4.9 s for Godot. The aim, 5 s on the largest, is not
reached. What is left is parsing: 142 MB of source on VS Code.

The complete lists, of 15,000 to 21,000 rows each, are the same on Spark and Godot. VS Code has 19 rows
more and Bun 5, all of them `getX` and `setX` that the accessor rule had hidden. `impact` with a large
diff searches the same way: 8.4 s → 5.8 s on Spark, 8.2 s → 3.9 s on Godot. On VS Code and Bun it ends at
its deadline as before, and has read more files by then. `affected` takes as long as it did.

Tried on the places of whole runs and left: to ask the facts of all files before any is parsed. On
godot and ASP.NET Core it saves 2 % of the parsing, on VS Code a sixth. A CSS class of VS Code (7,800 of
the names) no facts settle, and what is parsed for a sheet's names is parsed again for a script's:
35 of 142 MB. And to go by a file's indexed words where it has a name in prose alone: that saved 2 %
of the parses on VS Code and lost real uses, for the words take a program in a string that a value
cuts in two (`s"$a.close($b);"`) for prose.

Guards: `NameSteps.MembersOfOneBaseAreNotAskedAboutEachOther`, `NameSteps.ATemplateIsReadForWhatStandsInIt`
and `ManyUnused` in `engine_steps_test` (the work grows with the names and the files, not with their
product), `NameWords.WhatIsReadIsNotJudgedByItsWords`, and `engine_name_threads_test`
(several threads say what one does, wherever the limit or the deadline ends it, and open nothing once
the time is up).

## Measured: what reading a file costs (2026-12-28)

Nearly nine tenths of a cold index is reading files. `engine_extract_bench <project> [<ending>...]`
(`tests/engine/index/extract_bench.cpp`) reads them on one thread, one at a time, and prints a hash
of what is stored of each: a change to how files are read is held to the same hashes over whole
projects. Its instructions are counted with `valgrind --tool=cachegrind --cache-sim=no`.

**Build it as the published binaries are built**: clang, LTO, `-march=x86-64-v2`. The instructions in
10⁹ for a part of each project, 1.4.0's code against eec7ba11, which has all of the changes below:

| Part                           | 1.4.0 | after |        |
| ------------------------------ | ----: | ----: | -----: |
| django/db (Python)             |  6.02 |  5.51 |  −8.5% |
| hono/src (TypeScript)          | 14.26 | 11.39 | −20.1% |
| tokio/src (Rust)               | 12.31 | 10.52 | −14.5% |
| okhttp/src (Kotlin)            | 16.69 | 13.36 | −20.0% |
| laravel, Database (PHP)        |  4.07 |  3.84 |  −5.5% |
| gin (Go)                       |  4.55 |  4.00 | −12.2% |
| universal-lsp, resolve (C++)   |  5.13 |  4.14 | −19.2% |
| rails, activerecord/lib (Ruby) | 11.38 |  9.59 | −15.8% |

GCC says more, −9 to −40% with all of the changes: with its optimiser off it makes far slower
code of a lexer than clang does. Nobody downloads a binary of GCC's. The `perf` preset, and so the
gates of `perf.yml` and `micro.yml`, measure GCC without LTO: good for a comparison with themselves,
not for what a user gets.

What changed. The facts were the same for each of 18,265 files of ten projects each time:

- **A query passes by the nodes that concern none of its patterns.** Upstream finds out about each
  node's siblings, field, supertypes, parent and range before it looks whether any pattern could
  start there or any match waits for it (`cmake/patches/query_walk.inc`).
- **The lexers of C++, Kotlin and Ruby are compiled with optimisation.** tree-sitter writes a pragma
  against it into every large `parser.c`, 20 of ours. Without it the lexer's own instructions fall by
  4.1% of the whole for C++, 2.5% for Kotlin and 2.4% for Ruby, for 13 s that clang takes longer. All
  20 would take 142 s longer, Swift 34 and PowerShell 33 of them; what they gain was not measured
  (`ULSP_OPTIMIZED_LEXERS` in `cmake/Grammars.cmake`).
- **Injections are searched for only in a file that has the node they start from**
  (`#set! injection.node`): a template without a tag costs no search.
- **A field that a node must not have is looked for once a node**, not once for each pattern that
  says so: Ruby asks it of a call in 29.
- **C, C++ and Rust read comments and strings on a walk they do anyway** and not on one of its own.
- **Whether a name is somewhere in a node of a type** (`#has-ancestor?`) is found out once a node. Each
  name climbed to the top of the file, and the names of a sum of N terms are up to N levels down. C#
  asks it of every name: 8,000 terms took 6.3 s with GCC and take 0.05, 4,000 chained calls 5.4 and 1.5.

**The facts are not held in memory once they are on disk.** In an index of more than 256 files each
record goes on with the encoded facts of its segment ([cache.md](cache.md#before-the-first-checkpoint)).
`ulsp init`, medians of 5 runs, in GCC's `release` build, before and after this change alone:

| Project | User CPU              | Peak memory          |
| ------- | --------------------- | -------------------- |
| django  | 17.0 → 17.3 s (+1.4%) | 246 → 204 MiB (−17%) |
| rails   | 31.6 → 31.7 s (+0.5%) | 372 → 323 MiB (−13%) |
| laravel | 14.0 → 14.2 s (+1.9%) | 217 → 186 MiB (−14%) |

A chain of 4,000 calls takes 0.3 to 8 s (GCC), for each link waits for its arguments and each node is shown
to all that wait. That stays so: a cursor that shows a node only to those it can concern (`wip/query-cursor`,
taken out by eec7ba11) gained next to nothing on the projects measured, 4 % on okhttp, and its first form
decided patterns with an optional root wrongly.

Left for later: locals and references in one walk over the tree (the query for locals is 10 to 14% of the
instructions), and what `RustGivenItems::read` does, 15% of tokio.

Guards: `QuerySteps` in `analysis_steps_test`, `Injections.AFileWithoutTheNodesOfAPatternIsNotSearched`,
`Prose.OnTheWayOfAnotherWalkIsWhatOneOfItsOwnFinds`, and `analysis_query_analysis_test`, which decides
generated queries with upstream's `query.c` and with ours.

## Measured: a warm answer (2026-12-28)

The index is there and the process is warm: what an answer still costs. 1,613 calls on seven projects at
fixed commits, answered by the tools' own handlers (`engine_mcp_replay`): 1,440 are from
`bench/replay_calls.ts`, 40 names each of django, okhttp, tokio and gin, and 173 were written by hand, most
of them about hono, rack and this one. Release builds on a GitHub runner with 4 processors.
Instructions are callgrind's, one thread, a process for each kind of question: what the tools do for an
answer, with what the index decodes when it is first asked for, and without opening it. In the run that the
shares are from no parse was cut ([why that matters](../gotchas.md)), but for 2 of 455 of django's questions;
okhttp's questions are left out, where 24 of 290 were.

| Share of the instructions             |  `relations`, callers |      `explore` a name | `explore` a question |
| ------------------------------------- | --------------------: | --------------------: | -------------------: |
| of                                    | django, okhttp, tokio | django, okhttp, tokio |        django, tokio |
| parsing files, for what a place means |            39 to 60 % |            45 to 59 % |           46 to 58 % |
| unpacking and reading facts           |            13 to 22 % |              4 to 8 % |             5 to 9 % |

What else was asked of every file for every question, and what was done:

- **Whether a file is still the indexed one** is asked of the disk once an answer
  (`engine/index/disk_looks.hpp`). `explore` asked it for each of its searches. For the 43 explores of a
  name on each of the two projects, start of the process included:

  | System calls     |      `newfstatat` |               all |
  | ---------------- | ----------------: | ----------------: |
  | django `explore` | 284,099 → 145,700 | 406,815 → 267,800 |
  | tokio `explore`  |   69,794 → 35,608 |  110,566 → 76,146 |

  `relations` searches once and asks as often as it did. The instructions of `explore` are the same
  (within 1 %), and no time is claimed: the two runs had different processors.
- **What the paths and the languages say** (`engine/src/index/index_layout.hpp`). To know which imports are
  not the workspace's, 33 of 43 explores on django read all segments of all paths, 12.6 M instructions each
  time. And who may write a name was found out from the names of the languages, file by file. Both follow from
  which files there are, so a version of the index takes them over from the one before until a file comes or
  goes or a config document changes. For the 40 to 48 questions of a kind, both together (nothing is parsed
  for them, so a cut parse does not change these):

  | M instructions | `relations`, callers | `explore` a name     | `explore` a question |
  | -------------- | -------------------- | -------------------- | -------------------- |
  | django         | 439 → 12 of 1,926    | 1,424 → 15 of 10,811 | 1,745 → 26 of 29,900 |
  | tokio          | 135 → 4 of 1,346     | 384 → 5 of 6,240     | 658 → 8 of 17,981    |

All 1,242 answers of `relations`, `symbol` and `search` are the same to the byte as before. Of 371 of
`explore` 144 differ: what holds for a whole list is said once now, and other code has the room. They are
1.1 % shorter.

By the clock, 1.4.0's index and tools against this branch (46c5abb9, all that 1.5 changes and not these lines
alone), both built and asked on one runner: 360 questions over MCP with six projects open, by turns, five rounds
with fresh daemons, and the old build once more as a control. A kind of question is called faster only where its
median is lower in each round and the 95 % interval of the ratio lies under the control's.

| Median / one in twenty over, ms | before      | after       | after over before, by question | control |
| ------------------------------- | ----------- | ----------- | ------------------------------ | ------- |
| `explore`                       | 7.42 / 38.3 | 6.54 / 37.0 | 0.895 (0.877 to 0.920)         | 0.999   |
| callers                         | 1.63 / 5.4  | 1.55 / 5.4  | 0.929, but not in each round   | 1.009   |
| `search`                        | 0.32 / 0.7  | 0.33 / 0.9  | 1.060 (1.036 to 1.070)         | 1.018   |

So `explore` is a tenth faster, its slowest answers are not, and `search` takes some 0.02 ms more.

Tried and taken out: **the ranking of `explore`** is 7 % of it on django. It goes on from a symbol to 64 beside
it at most, three steps far, and puts all users of a hub in order for that. To look each symbol up once, and
to take the 64 without sorting the rest, cost less for one hub with 2,000 callers and more on every project:
789 → 818 M instructions on django, 460 → 495 on okhttp, 546 → 606 on tokio. Every edge was asked whether it is
wanted, where the walk stops at the 64th. And most symbols are first reached at the last step, so on okhttp
28,073 looks became 26,958.

Looked at and nothing in a warm answer: `FuzzyPattern::match` (about 1 M instructions at most in all searches of a
project; the 49 % [there](search-performance.md) are of a bench with 64 words), the ignore patterns and
`QueryGraph::adopt`.

Guards: `engine_steps_test` (`FileSteps`, `ExploreSteps.EachFileIsLookedAtOnceForAWholeAnswer`),
`engine_name_uses_test`
(`NameWords.LooksKeepWhatTellsTheirIndexFromTheNext`).

Limits that remain:

- **A third of the samples of `relations` on django are in `fstatat`**, one for each file that may write the
  name. That the watcher told of nothing is no proof that nothing was saved.
- **For small questions threads cost more than they save.** `relations`, median of the first look at a name on
  one thread and on four, in one run: gin 0.25 and 0.38 ms, okhttp 0.97 and 1.08, tokio 1.04 and 1.11.
- **The parses of `explore` run on one thread**, and they make its slowest answers. That stays so: to have
  other threads parse the next files ahead (`wip/warm-latency`) took a third more processor time for a tenth
  of the time in all first explores of six projects, on four threads against one, and gin was slower.

## Measured: what an editor asks of a large file (2026-12-30)

An editor asks for the code lenses of a file by itself, each time it is shown. In 1.6.0 that took 0.4 s on
a module of 200 definitions that one test file uses, 7.4 s on one of 400, and had no answer after 55 s
on one of 800: for each definition the server went through every reference of each file that uses it,
and for each reference of a constructor through those of its type. The highlights of a name, the
references in a buffer that is not saved, and the two ends of the call hierarchy each had one such walk
in them. In a file of 800 functions the highlights of a name that each function has for itself took
79 ms, and the callers of one that all of them call 2.7 s while the file was not saved (1.3 and 37 ms
with 100 functions).

The files that a request reads are read once for all of its answer now (`engine/src/index/file_refs.hpp`):
their references by name and by the symbol they are of. The settled references of a symbol, the lines of
its users and `ulsp export` ask the same table. Who asks once by a name has the file gone through for that
name alone, and who asks of thousands of files, as the rename of a hub does, keeps 4 M references at most.

Guards: `LspSteps` and `LspCallSteps` in `engine_steps_test` (a file 8 times as large takes at most 12
times the steps), and `engine_file_refs_test` (what is asked of many symbols together is what each is
told alone, over the fixtures of every language).

## Measured: what 1.7 asks of a file (2026-12-30)

`ulsp init` of vscode's `src/vs/editor` and `src/vs/base` (1,780 files) took 81.5 G instructions when 1.7 had
all that it finds out about calls, and the published 1.6.0 takes 72.4 G. Nearly all of the difference was in reading a file, in looks
that are asked of each reference, call or definition, and that say no:

| Asked                                                                      |  Took | Now                                                                 |
| -------------------------------------------------------------------------- | ----: | ------------------------------------------------------------------- |
| is this `const` of a function one of the top? (below)                      | 4.3 G | not asked of it                                                     |
| which field is `value`? 1.24 M times, against each name of the grammar     | 1.5 G | a thread remembers (`parse::field_id`)                              |
| what is the node's parent? 1.39 M times, a definition's by each reader     | 2.9 G | the extraction remembers (`parse::ParentCache`)                     |
| does `instanceof` stand before the name? Its parent says so                | 0.8 G | the classes are found from the word (`extract::CheckedClasses`)     |
| is there a comment behind `this.row`? A list of them is a walk of the tree | 0.8 G | not where an `=` follows, which starts none (`types::value_writes`) |

With these it is 76.4 G, and 1.6.0 built by the same compiler from its own source takes 75.0 G: **1.9% more**. The
published 1.6.0 is no measure for that: clang compiles it with `-O3` and a link that sees the whole program
(`release-static`), and GCC the build that was counted, with `-O2` (`release`). The parser alone, which is the same
code and reads the same, takes 17.0 G there and 19.2 G here. Count two builds of one preset.

| Part of `init`, in G instructions                  | 1.6.0 |  1.7 |
| -------------------------------------------------- | ----: | ---: |
| tree-sitter's parser                               |  19.2 | 19.2 |
| the queries                                        |  19.0 | 19.5 |
| the types: what each call passes is read, and more |   9.1 | 10.4 |
| writing the types down (`types::annotate`)         |   1.9 |  1.3 |
| the index and who means whom                       |   8.8 |  9.3 |
| all of it                                          |  75.0 | 76.4 |

The profile of the compiler is not in these numbers, and takes off ten times as much
([below](#measured-a-profile-for-the-compiler-2026-12-30)).

What a call passes is read in the tree, 3,000 instructions each. A function that is called in more than eight
ways is told of none (`CalledTypes`), so since then its other calls are not read.

**What is only at the top starts at the root.** `(program [(lexical_declaration ...) ...])` is run apart from the
other patterns, and only as deep as it reaches ([rooted patterns](../analysis/README.md)). For some days of 1.7
these patterns started at the declaration and asked `#has-parent?` where it stands: 0.87 of the time in
tree-sitter's WebAssembly build, which runs all patterns together, and 1.27 in `ulsp`. A `const` in a
function had twenty matches open behind its name, one for each kind of value. Instructions of all queries over
60 files of vscode (1.27 MB):

| `facts` query of TypeScript                                                          | Instructions | To 1.6.0 |
| ------------------------------------------------------------------------------------ | -----------: | -------: |
| 1.6.0                                                                                |      1,389 M |          |
| 1.7, starting at the declaration                                                     |      1,763 M |   +26.9% |
| 1.7, starting at the root                                                            |      1,419 M |    +2.1% |
| of these: `require` and `import()` of a template, `module.require`, a bare `require` |       17.8 M |    +1.3% |
| `declare const`, and what a `.d.ts` says of its file                                 |        5.3 M |    +0.4% |
| `let x = y as T`                                                                     |        2.9 M |    +0.2% |
| what a namespace and a `declare module` hold                                         |        2.2 M |    +0.2% |
| `new shop.Till()`                                                                    |        1.2 M |    +0.1% |

Both forms of 1.7 found the same 68,696 definitions and 396,934 edges in the 1,780 files. In 23,600 more of bun, React, the
TypeScript compiler and its test cases they differ in four files, by an exported variable that is not at the
top: inside of an error, or behind `if (x)`, `with (x)` or a label. 1.6.0 did not have those either.
`query_steps_test` holds the three queries to it: a local `const a = b` costs at most twice what `a = b` does.

**Count a query in `ulsp`, not alone.** Its text lies in the binary as it is: a copy of the binary with another
text there, blanks up to the old length, counts a change with no build, by `valgrind --tool=callgrind` and what
`parse::run_query` takes in it. (The process then analyzes that query itself, which is no part of a run.)

**Matches that wait are not compared again.** tree-sitter compares all that one pattern has in progress from
one node, at every node where some pattern starts: 39% of what C#'s queries took over 60 files of aspnetcore,
9% of Elixir's. The patched walk does it when one of them has moved (`cmake/patches/tree-sitter-query.cmake`).

The queries of the other languages, 1.7 against 1.6.0, on some 60 files of one project each: Elixir +4.8% (the
module that a function is called of 2.4%, `defmacro __using__` and `defimpl` 1.2% each; 2% of reading a file),
Rust +1.6%, Ruby +1.4%, Scala +1.1%, Java +0.9%, Swift +0.6%, Kotlin and Go +0.5%, C#, Dart and C++ +0.3% or
less, PHP 0, Python −0.5%, Lua −0.7%.

## Measured: a profile for the compiler (2026-12-30)

The release binary is compiled with the counts of an earlier run
([how they are made](releasing.md#the-profile)). The published 1.6.0 against the same source, built in the
same container with the profile: one GitHub runner, the two by turns, medians of seven runs each. The
profile is from fastapi, ripgrep, hono, rack, chi, javapoet, fmt, this repository and our samples; it never
saw the five projects below.

| Less than 1.6.0 | `init`, CPU time | `init`, by the clock | `explore`, by the clock |
| --------------- | ---------------: | -------------------: | ----------------------: |
| django          |           18.1 % |               16.5 % |                  13.6 % |
| neovim          |           19.8 % |               19.4 % |                  12.5 % |
| swift-nio       |           17.4 % |               17.4 % |                  10.0 % |
| tokio           |           18.6 % |               16.4 % |                  16.7 % |
| zod             |           18.8 % |               18.9 % |                  16.1 % |

`explore` is read to 0.01 s of 0.1 to 0.3, so its shares are rough; `search` is too short to tell. The peak
of the memory is the same.

**The binary is smaller too**, because the profile says what never runs:

| The same source, built with                         |    Size |
| --------------------------------------------------- | ------: |
| no profile: 1.6.0 as published                      | 97.5 MB |
| a profile without what never ran (`--sparse`)       | 99.7 MB |
| the whole profile                                   | 94.7 MB |
| the whole profile, what never ran compiled for size | 94.1 MB |

- **So do not make the profile smaller.** Without the functions that never ran it packs to 0.7 MB and not
  1.2, and of a function that is not in it the compiler knows nothing: it is compiled for speed. With counts
  of zero it is known to be cold. It costs no speed: `init` took 14.5 to 17.8 % less CPU than 1.6.0 with the
  first, 15.1 to 18.1 % with the second. Each was measured on a runner of its own, and those differ in speed,
  so which of the three is the fastest is not known.
- **It is mostly tree-sitter**: 39 % of all that was counted is in its `lib.c`, 14 % in one function,
  `ts_query_cursor__advance`.
- **What does not have it**: the `perf`, `bench` and `micro` presets, whose numbers are compared with their own
  from before. So no number of theirs is the published binary's.

Limits that remain: this was measured on Linux x86-64 alone. arm64 takes the same counts: clang gives 320 of the
338 functions of `lib.c` the same hash there. How much macOS and Windows gain is not measured.
