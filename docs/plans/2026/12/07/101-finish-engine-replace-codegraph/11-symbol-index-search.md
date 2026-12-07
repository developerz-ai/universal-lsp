# 11 — Symbol index, search, ranking

> Part of [overview.md](overview.md). Depends on: 05, 07, 09, 10. Blocks: 13, 14, 15.
> Owner agent: `analysis-dev`. Area: `analysis/src/index/`, `analysis/src/search/`, `analysis/src/rank/`, `tests/analysis/`.

## Why

codegraph search is lexical FTS5 with no camelCase subword recall (their issue #1520);
natural-language queries miss. Agents send bags of names _and_ questions.

## Files

| File                             | Job                                                                                                                                                                                                                                                                    |
| -------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `index/symbol_table.{hpp,cpp}`   | SoA columns: `name_sid, qname_sid u32, kind u8, lang u8, file u32, start/end byte u32, node_id u64, body_xxh3 u64, sig_xxh3 u64, pr_score f32, flags`. Graph holds topology only.                                                                                      |
| `index/interval_index.{hpp,cpp}` | Per file sorted `(start,end,sym)` → enclosing-symbol lookup for `file:line` (diffs, stack traces, grep hits).                                                                                                                                                          |
| `search/trigram.{hpp,cpp}`       | clangd-dex style: trigrams of lowercased name + segment-head trigrams (camel/snake/digit boundaries) + 1–2 char tokens; postings u32 delta+varint; galloping intersection, shortest first.                                                                             |
| `search/prefix.{hpp,cpp}`        | Sorted `(lower name, sym)` array, binary search; front-coding past 32 MB.                                                                                                                                                                                              |
| `search/fuzzy.{hpp,cpp}`         | clangd FuzzyMatch-style DP on candidates only (segment-aware bonuses).                                                                                                                                                                                                 |
| `search/query_parse.{hpp,cpp}`   | Split a query into code-shaped tokens (identifiers, `a.b`, `path/x.ts`, `Class::m`) vs words; stopwords; subword split; natural-language questions tokenized server-side (agents pass sentences — research.md agent-UX).                                               |
| `search/bm25.{hpp,cpp}`          | BM25 over identifier subwords + path segments + doc-comment head; per-workspace stats.                                                                                                                                                                                 |
| `search/text_scan.{hpp,cpp}`     | Literal/regex grep over mmapped files (SIMD `memchr`-class scan; regex via a vendored engine only if 06 adds one — default: literal + simple glob). Hits mapped to enclosing symbols. Trigram content index **deferred** until grep p99 > 100 ms on corpus (ADR note). |
| `rank/score.{hpp,cpp}`           | `fuzzy × kind prior × log(1+PR) × proximity(focus file/dir/module) × BM25 × provenance` ; generated/test/vendor deprioritized (config).                                                                                                                                |
| `rank/pagerank_job.{hpp,cpp}`    | Global PR via graph-lite `pagerank` (05) on calls+references+imports after each settle (incremental: recompute if > 1% edges changed, else keep); personalized PR on demand for context packs.                                                                         |

## Tests

- Recall/precision table on a labelled query set (`tests/analysis/fixtures/search/queries.tsv`:
  query → expected top-3) — camelCase fragments, typos, `file.ts:Class.method`, questions.
- Latency bench (23): exact ≤ 0.5 ms, fuzzy p99 ≤ 5 ms at 1M symbols.
- Determinism: identical results for identical index across thread counts.

## Done when

- Labelled query set top-3 hit rate ≥ 0.9; latency targets met in bench.
