# The engine cache

Where a workspace's index persists between processes, and how a warm start uses
it. Location and marker are [ADR 0014](../architecture/decisions/0014-engine-cache-location-and-index-marker.md);
code is `engine/src/cache/` and `engine/src/index/workspace_index.cpp`.

## Layout

```
$XDG_CACHE_HOME/ulsp/<xxh3-64(realpath root)>/     0700, owner-checked
  index.ulix        the container (below); written last, atomically
  facts-<seq>.ulf   facts segments: append-only, content-addressed
  pack-<seq>.ulp    packs: the large sections as content-addressed chunks, append-only
  lock              flock'd by a checkpoint writer
  writer.lock       flock'd for life by the one process that writes this cache (ADR 0015)
  ulsp.log          rotating, size-capped

<root>/.ulsp/index.json   the marker dz stats — a contract (ADR 0014)
<root>/.ulsp/.gitignore   "*"
```

`index.ulix` is a section table with an XXH3 checksum per section, verified eagerly
on open (same principles as graph-lite's format, separate code — the boundary). The
large sections (VIEW, SEARCH, RESOLVE) live in packs; index.ulix's PACKS section names
each one's chunks (pack, offset, length, XXH3-128), verified before the body is used.
Sections:

| Section            | Holds                                                                                     | Read by                     |
| ------------------ | ----------------------------------------------------------------------------------------- | --------------------------- |
| META, LANGS        | engine version, root, epoch, sequence, graph node end, complete, base; extractor versions | every open                  |
| FILES, MERKLE      | path, stat, content hash, verified time; directory tree of hashes                         | reconcile (no-op `sync`)    |
| FACTS              | the facts segments this checkpoint names, with their keys                                 | answers                     |
| RECORDS            | path → facts key, graph node ids                                                          | answers                     |
| VIEW (30 sections) | the read model: symbol table columns, strings, row/node maps, query-graph adjacency       | answers, **zero-copy mmap** |
| SEARCH             | the search index (trigram, prefix, BM25 postings) of exactly that read model              | `search`, `symbol`          |
| RESOLVE            | per source file: import resolutions, resolved edges, consulted names, import stems        | going live (integrating)    |
| PACKS              | the packs, and every packed section's chunks                                              | every open                  |

A segment file is a ulix container too (one section of encoded `FileFacts`, each
column delta + varint encoded: `engine/cache/column_codec.hpp`; RESOLVE's columns
and RECORDS' node ids too). An empty string reference is one byte, a one-line range
implies its end column, a reference's context, receiver typing and path flag share a
byte; SEARCH's BM25 postings are row gaps + varints. A pack (`engine/cache/pack_store.hpp`) is a 16-byte header and 8-byte-aligned
chunks; each chunk is contiguous in its mapping, so VIEW and SEARCH stay zero-copy. The
layout is not a contract: a format change bumps `ulix_format` and old caches rebuild.

**No graph file.** The committer's graph-lite graph is derived data: its nodes are the
records' node ids, its edges the resolutions. Storing it cost 40-50% of the cache
(197 MB of 471 MB on developerz.ai, most of it a property record per edge), so a
process that goes live rebuilds it in one graph-lite bulk build instead (~0.3 s at 2M
edges). META keeps the graph's node end — one past the largest node id it ever issued
— so a rebuilt graph never issues a dead node's id again
(`engine_incremental_test…ARestoredGraphNeverReusesANodeId`). Provenance and candidate
counts live in the edge's tag (`analysis/graph/vocabulary.hpp`), not in properties.

## Checkpoint — incremental

After `init`/`sync`/`settle`, every 5 minutes while dirty (`maybe_checkpoint`), and on
shutdown. A checkpoint writes:

- **facts**: only facts no segment named by the previous checkpoint holds, as one new
  `facts-<seq>.ulf` (a 1-file edit: ~10 KB). Once more than half the named keys are
  dead, the live facts are rewritten into one segment and the old ones go.
- **packs**: only chunks no named pack holds, streamed into one new `pack-<seq>.ulp`.
  A read-model column is one chunk per copy-on-write segment (4096 rows), so an edit
  rewrites the segments it touched — the tail and a tombstone — not the column; other
  sections are one chunk each, reused when their bytes did not change. RESOLVE is
  carried over without decoding while the committer is not live, SEARCH while the
  model is the one it was saved for. Past half dead, the live chunks are rewritten
  into one pack. developerz.ai, 1-file edit: 43 MB (the rebuilt search) instead of a
  213 MB index rewrite.
- **index.ulix**: rewritten — small now (file table, records, Merkle tree, pack
  index: 10 MB on developerz.ai). The read model is written compacted when more
  than 5% of it is tombstones.

Order makes a crash harmless: new segments and packs under new names,
then `index.ulix` atomically replaced to name them, then files no index names are
removed. Nothing is assembled in memory: sections stream into the pack as they are
encoded. Pinned by `engine_cache_test.CacheTest.ACrashAtEveryCheckpointStep…` (steps
`facts`, `pack`, `write`, `write-half`, `fsync`, `rename`),
`engine_pack_store_test` and `engine_read_model_test`.
No WAL: the source tree is the log.

## Warm start

1. Open: map `index.ulix` and every pack it names (a concurrent cleanup can no longer
   take one away), verify index.ulix's checksums, decode META, LANGS, FILES (ms).
2. Reconcile: walk the disk against FILES' stat triples; only moved files are
   rehashed. A no-op `sync` stops here — it never decodes facts or resolutions.
3. Answers (`load_answers`): verify the packs' chunks, decode facts and RECORDS, map
   VIEW and SEARCH. Nothing is
   rebuilt and **no graph is built**: answers read the read model. A query verb
   starts this decode on the pool (`prefetch_answers`) while step 2 walks.
4. Going live (the first integration, or `prepare_live()` in the background for a
   long-lived index): restore the resolver and the materializer from RESOLVE and the
   records' node ids, and bulk-build the graph from them — no file is re-resolved.
   Then a change re-resolves only its dependents (`engine_incremental_test` pins the
   counters). Resolutions that do not fit (a node id at or past the saved node end, a
   count that disagrees) are logged and every file is re-resolved from the records.

Until a change is integrated, every answer carries the pending files.

## The read model

`engine/index/read_model.hpp`: records, symbol table, row/node maps and the query
graph's adjacency, every column a `core::CowArray` (4096-element copy-on-write
segments) over one append-only `core::StringStore`. A commit copies the published
model (O(segments)), applies the change in O(change) — a changed file's rows are
appended and the old ones tombstoned, a kept graph node keeps its dense index, only
adjacency lists whose content changed get a new slice — and publishes it. Past 25%
garbage the model is compacted (O(N)). Snapshots of a previous version are never
written again: readers need no lock.

## Invalidation — never a wrong answer

| Condition                                                               | Effect                                                 |
| ----------------------------------------------------------------------- | ------------------------------------------------------ |
| bad magic, format, size, any checksum, inconsistent view                | discarded with the reason logged; full rebuild         |
| resolutions or node end unusable                                        | answers still served; integration re-resolves all      |
| checkpoint of another root                                              | not used                                               |
| a language's extractor version changed (grammar, rules, plugin, engine) | only that language's files re-extract                  |
| facts missing from an overlay base                                      | the workspace re-integrates; only those files re-parse |

## Overlay

A workspace can start from another index, read-only: a linked git worktree from its
main checkout's cache (automatic), any checkout from a snapshot (`--base <dir>`), and a
checkpoint taken over a base keeps following that base on later opens. Facts are keyed
by content hash, so an unchanged file reuses the base's facts and only differing files
parse; the workspace's own segments store only facts the base lacks. Review-at-sha:
`ulsp index snapshot <dir>` (links index, packs and segments) under a live writer, then
`ulsp sync <checkout> --base <dir>`.
