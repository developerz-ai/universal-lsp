# The engine cache

Where a workspace's index persists between processes, and how a warm start uses
it. Location and marker are [ADR 0014](../architecture/decisions/0014-engine-cache-location-and-index-marker.md);
code is `engine/src/cache/` and `engine/src/index/workspace_index.cpp`.

## Layout

```
$XDG_CACHE_HOME/ulsp/<xxh3-64(realpath root)>/     0700, owner-checked
  index.ulix        the container (below); written last, atomically
  facts-<seq>.ulf   facts segments: append-only, content-addressed
  graph-<seq>.bin   the graph, graph_lite_save (v1 today; v2 when #64 lands)
  lock              flock'd by a checkpoint writer
  writer.lock       flock'd for life by the one process that writes this cache (ADR 0015)
  ulsp.log          rotating, size-capped

<root>/.ulsp/index.json   the marker dz stats — a contract (ADR 0014)
<root>/.ulsp/.gitignore   "*"
```

`index.ulix` is a section table with an XXH3 checksum per section, verified eagerly
on open (same principles as graph-lite's format, separate code — the boundary).
Sections:

| Section            | Holds                                                                                                     | Read by                     |
| ------------------ | --------------------------------------------------------------------------------------------------------- | --------------------------- |
| META, LANGS        | engine version, root, epoch, sequence, graph file, complete, base; extractor versions                     | every open                  |
| FILES, MERKLE      | path, stat, content hash, verified time; directory tree of hashes                                         | reconcile (no-op `sync`)    |
| FACTS              | the facts segments this checkpoint names, with their keys                                                 | answers                     |
| RECORDS            | path → facts key, graph node ids                                                                          | answers                     |
| VIEW (30 sections) | the read model: symbol table columns, strings, row/node maps, query-graph adjacency                       | answers, **zero-copy mmap** |
| SEARCH             | the search index (trigram, prefix, BM25 postings) of exactly that read model                              | `search`, `symbol`          |
| RESOLVE            | per source file: import resolutions, resolved edges + their graph edge ids, consulted names, import stems | going live (integrating)    |

A segment file is a ulix container too (one section of encoded `FileFacts`). The
layout is not a contract: a format change bumps `ulix_format` and old caches rebuild.

## Checkpoint — incremental

After `init`/`sync`/`settle`, every 5 minutes while dirty (`maybe_checkpoint`), and on
shutdown. A checkpoint writes:

- **facts**: only facts no segment named by the previous checkpoint holds, as one new
  `facts-<seq>.ulf` (a 1-file edit: ~10 KB). Once more than half the named keys are
  dead, the live facts are rewritten into one segment and the old ones go.
- **graph**: a new `graph-<seq>.bin` only when the graph changed since the file it
  follows (materializer counters); a body or comment edit keeps the old file.
- **index.ulix**: rewritten (no facts, no graph). The read model is written
  compacted when more than 5% of it is tombstones.

Order makes a crash harmless: new segments and graph files under new names, then
`index.ulix` atomically replaced to name them, then files no index names are removed.
Pinned by `engine_cache_test.CacheTest.ACrashAtEveryCheckpointStep…` (steps `facts`,
`graph`, `write`, `write-half`, `fsync`, `rename`) and `engine_read_model_test`.
No WAL: the source tree is the log.

## Warm start

1. Open: map `index.ulix`, verify every checksum, decode META, LANGS, FILES (ms).
2. Reconcile: walk the disk against FILES' stat triples; only moved files are
   rehashed. A no-op `sync` stops here — it never decodes facts or the graph.
3. Answers (`load_answers`): decode facts and RECORDS, map VIEW and SEARCH. Nothing is
   rebuilt and **the graph is not loaded**: answers read the read model. A query verb
   starts this decode on the pool (`prefetch_answers`) while step 2 walks.
4. Going live (the first integration, or `prepare_live()` in the background for a
   long-lived index): load the graph, restore the resolver and the materializer from
   RESOLVE — no file is re-resolved. Then a change re-resolves only its dependents
   (`engine_incremental_test` pins the counters). A cached graph that does not load,
   or resolutions that do not fit, are logged and the graph is rebuilt from the records.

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
| graph file unusable                                                     | answers still served; integration rebuilds the graph   |
| checkpoint of another root                                              | not used                                               |
| a language's extractor version changed (grammar, rules, plugin, engine) | only that language's files re-extract                  |
| facts missing from an overlay base                                      | the workspace re-integrates; only those files re-parse |

## Overlay

A workspace can start from another index, read-only: a linked git worktree from its
main checkout's cache (automatic), any checkout from a snapshot (`--base <dir>`), and a
checkpoint taken over a base keeps following that base on later opens. Facts are keyed
by content hash, so an unchanged file reuses the base's facts and only differing files
parse; the workspace's own segments store only facts the base lacks. Review-at-sha:
`ulsp index snapshot <dir>` (links index, graph and segments) under a live writer, then
`ulsp sync <checkout> --base <dir>`.
