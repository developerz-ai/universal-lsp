# Symbol search and ranking: measured (2026-12-14)

Plan slice 11 (`analysis/src/search`, `analysis/src/rank`). The targets and the other
engine numbers are in [performance.md](performance.md); this page is the before/after of
one change to the search and ranking internals. Answers did not change: see
[Same answers](#same-answers).

## How it was measured

`build/perf/tests/analysis/analysis_search_bench 1000000` (`perf` preset, gcc `-O3`):
1M synthetic symbols, 500 queries per row, then PageRank on a synthetic graph of 1M
nodes and 4.5M edges. The host was shared with other builds (load average 13–18 on 8
cores), so the wall-clock numbers are inflated on both sides: the old and the new binary
were run back to back, twice each, and the table gives both runs. Instruction counts
(callgrind, 150k symbols) do not depend on the load.

`perf record` was not available on the host (`perf_event_paranoid` 4); the profile is
callgrind's. Before the change it put 43% of all instructions in `fuzzy_match`, 9% in
`all_of`, 9% in sorting every hit, 8% in the typo edit distance and 10% in hash maps.

## Latency, 1M symbols

p50 / p99 ms per query. Before: two runs. After: two runs.

| Query                        | before (p50 / p99)            | after (p50 / p99)             | Target (p99) |
| ---------------------------- | ----------------------------- | ----------------------------- | ------------ |
| exact lookup                 | 0.003 / 0.015 · 0.003 / 0.027 | 0.003 / 0.014 · 0.003 / 0.031 | ≤ 0.5        |
| exact name, ranked           | 0.164 / 0.74 · 0.162 / 0.55   | 0.182 / 0.86 · 0.182 / 0.55   |              |
| fuzzy fragment (4–9 chars)   | 4.96 / 13.1 · 5.03 / 15.4     | 2.87 / 10.0 · 2.71 / 8.2      | ≤ 5          |
| fuzzy typo (transposition)   | 4.10 / 37.6 · 4.02 / 13.2     | 2.53 / 5.4 · 2.52 / 6.8       | ≤ 5          |
| short prefix (2–3 chars)     | 3.64 / 6.9 · 3.91 / 10.1      | 2.30 / 4.3 · 2.39 / 5.0       |              |
| abbreviation (`paCoUs`)      | 0.377 / 7.4 · 0.369 / 7.8     | 0.344 / 5.5 · 0.353 / 6.2     |              |
| question ("where do we … ?") | 30.1 / 44.8 · 31.3 / 54.6     | 11.0 / 18.7 · 11.0 / 18.4     |              |

The p99 columns are not a verdict on the ≤ 5 ms target: on this host the old binary
measured 13–37 ms where a quiet runner measured 4.6–5.0 ms. The CI `perf.yml` cell is
what decides it.

| Other                                         | before       | after       |
| --------------------------------------------- | ------------ | ----------- |
| search index, heap (1M symbols)¹              | not measured | 121.3 MB    |
| bench peak RSS (table + index + queries)      | 801 MB       | 628 MB      |
| index build                                   | 11.3–14.9 s  | 6.7–7.5 s   |
| saved size (format unchanged)                 | 93.9 MB      | 93.9 MB     |
| load from saved bytes                         | 642–668 ms   | 590–695 ms  |
| PageRank, 1M nodes / 4.5M edges               | 2.05–2.57 s  | 1.32–1.55 s |
| bench user CPU, whole run                     | 40.0–42.8 s  | 20.8–22.4 s |
| instructions, whole bench at 150k (callgrind) | 40.5 G       | 21.3 G      |
| instructions in `SymbolSearch::search`        | 35.0 G       | 17.7 G      |
| instructions building the index               | 3.74 G       | 2.03 G      |

¹ The first version of this page said 160.8 → 39.7 MB. Both figures came from
`mallinfo2().uordblks`, which leaves out mmap-backed blocks, and the new index is a few
large arrays past the mmap threshold: 39.7 MB undercounted it by 82 MB. The bench now adds
`hblkhd`; the old layout was not re-measured with it, so there is no like-for-like heap
figure. Peak RSS of the whole bench, which counts everything, fell 173 MB.

## What changed

- **Trigram postings** are varint-coded as rows are added (no raw row list per token)
  and a finished index is six flat arrays, tokens ascending, in place of a map of two
  heap vectors per token. Intersection is a leapfrog join that stops at the caller's
  limit; a cursor decodes a block of 128 rows at a time and gallops over block skips.
  Before, the shortest list was decoded whole and then cut to the limit.
- **BM25 postings** stay in memory as the saved (row gap, frequency) varint pairs:
  a posting was an 8-byte struct. A query adds into one float per row (a per-thread
  array, given back after the query past 2M rows and not touched when no term matches) and keeps the best 200 in a bounded heap; before it built a hash map of every
  matching row. The path's terms are split and stemmed once per file, not per symbol.
- **Fuzzy matching**: the pattern is normalized once per token (`FuzzyPattern`), nothing
  allocates per candidate, and the DP table is kept as the positions where the name has
  the pattern's letter, read from a bit set per letter. The typo distance fills only the
  diagonal band the allowed edits can reach, once, where it ran four full matrices.
- **Top-k**: hits go through a bounded heap; a candidate whose score ceiling
  (`rank::score_ceiling`: name, BM25 and PageRank known, everything else at its largest)
  is under the worst kept hit is dropped before its kind, path and qualified name are
  read. A score above its ceiling throws.
- **Prefix array**: sorted on an 8-byte integer head before comparing bytes; rows that
  share a name share its bytes after a build, as they already did after a load.
- **PageRank**: push iteration over out-edges with one division per node, and a CSR
  built by sorting each node's edges instead of all edges at once.

## Measured and not done

- **Warm-started PageRank.** On the bench graph with 1% of edges moved, starting from
  the previous scores converges in 14 iterations against 17 cold, and 236k of 1M stored
  scores then differ from a cold run on the same graph. Scores would depend on the edit
  history, and symmetric nodes would stop tying exactly. Every run starts cold;
  `SearchQuality.PageRankGivesIndistinguishableNodesIdenticalScores` pins the ties.
- **WAND / MaxScore for BM25.** After the change a question's cost is its name
  candidates (up to 4,000 fuzzy matches per word; the `search` tool and `ulsp search`, which
  filter and give a total, look at all of them), not BM25: `Bm25Index::score` is 4% of the
  bench's instructions. Not built.
- **A different list coding (bit-packed blocks, bitmaps).** The saved format is a
  persistence contract the engine cache pins; it is byte-identical before and after.

## Still open

- `FuzzyPattern::match` is 49% of the bench's instructions (about 1,000 per candidate).
  Where inside it they go was not measured: the perf binary has no line info.
- The typo fallback (`TrigramIndex::some_of`) still walks every posting of every query
  trigram. It keeps its exact tie rule (the row that reached the threshold on an earlier
  token wins), which rules out skipping the longest lists without more bookkeeping.
- "exact name, ranked" p50 is 0.18 ms against 0.16 ms before: a full name is fifteen
  dense lists, and a leapfrog join over lists of like density costs more per row than
  the scan it replaced. It is inside the 0.5 ms exact target.
- The bench vocabulary is 64 words, uniformly drawn: every posting list is long. Real
  names are skewed, which favours the skips; no real corpus was measured here.

## Same answers

- `analysis_search_bench` prints a hash per row of every hit (row and score bits) its
  500 queries returned. All six hashes are equal between the old and the new binary at
  1M symbols.
- `tests/analysis/fixtures/search/golden_top10.tsv` (top ten of 57 queries) and
  `fuzzy_scores.tsv` (106 pattern/name scores) were written by the old code and are
  compared by `analysis_search_quality_test`.
- Property tests against brute-force scans: trigram AND and some-of, prefix and exact
  lookup, fuzzy = subsequence, typo distance against the full matrix, BM25 best-k, a
  smaller limit is a prefix of a larger one, ties in row order.

## Later: names in the order they match

As of 2026-12-25 names typed are ordered by how a definition's name holds them before anything
else ([mcp.md](mcp.md#explore-layout-a-public-contract-adr-0012)), so five of the six hashes, all
but the one of the questions, and one row of `golden_top10.tsv` are other ones than above.
Where each name holds the pattern is looked up as well. Old and new sources, both gcc `-O3`, run in
turns, seven times each, on a host shared with other builds:

| 500 queries per row, 1M symbols, median of 7 runs  | before (p50 / p99) | after (p50 / p99) |
| -------------------------------------------------- | ------------------ | ----------------- |
| exact name, ranked                                 | 0.134 / 0.40 ms    | 0.124 / 0.38 ms   |
| fuzzy fragment                                     | 2.08 / 5.5 ms      | 2.11 / 5.5 ms     |
| fuzzy typo                                         | 1.38 / 3.0 ms      | 1.29 / 2.7 ms     |
| short prefix                                       | 1.94 / 6.0 ms      | 1.98 / 3.3 ms     |
| question                                           | 15.3 / 26.6 ms     | 15.1 / 25.9 ms    |
| instructions in `search`, 100k symbols (callgrind) | 41.6 G             | 42.0 G            |
