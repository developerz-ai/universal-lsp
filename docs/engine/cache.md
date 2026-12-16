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
  last-used         root, its device/inode/birth; mtime = last use (see Hygiene)
  ulsp.log          rotating, size-capped
$XDG_CACHE_HOME/ulsp/.sweep                        mtime = the last automatic sweep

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
| FILES              | path, stat, content hash, verified time                                                   | reconcile (no-op `sync`)    |
| FACTS              | the facts segments this checkpoint names, with their keys                                 | answers                     |
| RECORDS            | path → facts key, graph node ids                                                          | answers                     |
| KEYWORD_TARGETS    | Python keyword-label reference rows, each with its callee's node id and parameter row     | navigation                  |
| VIEW (28 sections) | the read model: symbol table columns, strings, row/node maps, query-graph adjacency       | answers, **zero-copy mmap** |
| SEARCH             | the search index (trigram, prefix, BM25 postings) of exactly that read model              | `search`, `symbol`          |
| RESOLVE            | per source file: import resolutions, resolved edges, consulted names, import stems        | going live (integrating)    |
| PACKS              | the packs, and every packed section's chunks                                              | every open                  |

A segment file is a ulix container too (one section of encoded `FileFacts`, each
column delta + varint encoded: `engine/cache/column_codec.hpp`; RESOLVE's columns
and RECORDS' node ids too). An empty string reference is one byte, a one-line range
implies its end column, a reference's context, receiver typing and path flag share a
byte. SEARCH stores BM25 postings as row gaps and prefix keys as shared prefixes.
Facts bodies, SEARCH, RESOLVE and index.ulix's FILES, RECORDS and KEYWORD_TARGETS are
cold blocks (`engine/cache/cold_block.hpp`): one Zstandard frame each (level 3) when
it shrinks them. FILES and RECORDS spell every path, and RECORDS a content hash twice:
a third of their size as a frame. Their payloads decode when an open, a query or the
resolver needs them. VIEW remains mapped directly from its 8-byte-aligned pack chunks.
A format change bumps `ulix_format` and rebuilds old caches. That number is all that tells
one layout from another, so the bytes of a fixed checkpoint are pinned beside it
(`engine_cache_test CacheLayout.ChangesOnlyWithItsFormatNumber`).

**Stored once.** A definition's body and signature hashes are in its file's FACTS
entry (the digests), not in VIEW columns as well: the symbol diff is their one reader
and decodes the digests of the files it compares (`engine_cache_test
…ASymbolDiffAfterAWarmStartReadsTheHashesFromTheFilesDigests`). 16 bytes a symbol.

VIEW stores the graph as one CSR offset array and one packed edge array per direction.
Each edge array records its byte width and candidate bit count. A reader maps both
arrays and decodes individual edges while traversing. A live edit overrides the
affected adjacency rows in copy-on-write pages and leaves the original offsets mapped.

**No graph file.** The committer's graph-lite graph is derived data: its nodes are the
records' node ids, its edges the resolutions. Storing it cost 40-50% of the cache
(197 MB of 471 MB on developerz.ai, most of it a property record per edge), so a
process that goes live rebuilds it in one graph-lite bulk build instead (~0.3 s at 2M
edges). META keeps the graph's node end — one past the largest node id it ever issued
— so a rebuilt graph never issues a dead node's id again
(`engine_incremental_test…ARestoredGraphNeverReusesANodeId`). Provenance and candidate
counts live in the edge's tag (`analysis/graph/vocabulary.hpp`), not in properties.

## Checkpoint — incremental

The CLI verbs `init`/`sync`/`settle` checkpoint when they finish. A long-lived process
(daemon, runner mode) follows one cadence, `WorkspaceIndex::maybe_checkpoint`, whether
the trigger is background indexing or a `settle` request: at once when the index first
becomes complete while the cache on disk is not (readers and reloads start from there),
otherwise at most every 5 minutes while dirty — counted from the last checkpoint written
or loaded warm — and on eviction and shutdown. Never per edit: a checkpoint rebuilds the
search and encodes a pack, and an agent's edit storm paid that for every write (the
nightly soak's RSS slope; `engine_mcp_memory_test` holds it). Readers lose nothing by
it: they integrate disk changes themselves (ADR 0015). A checkpoint writes:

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
3. Answers (`load_answers`): verify the packs' chunks, decode RECORDS, map VIEW and
   SEARCH, and read each facts entry's header only — key, `FactsSummary` (language,
   definition count, unparsed / syntax-error flags) and failure. The facts themselves
   stay encoded in the mapped segment until a consumer calls `Extracted::facts()`
   (`engine_cache_test NeitherAWarmSearchNorGoingLiveDecodesFileFacts`): a warm
   `ulsp search` on developerz.ai went from 0.54 s CPU / 600 MB to 0.20 s / 445 MB, and
   a daemon's answers-only heap from 272 MB to 60 MB. A checkpoint copies an undecoded
   entry's bytes as they are. Nothing is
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

| Condition                                                               | Effect                                                                                                                                                                                                                              |
| ----------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| bad magic, format, size, any checksum, inconsistent view                | discarded with the reason logged; full rebuild                                                                                                                                                                                      |
| an entry that does not decode, met while serving (checksums are right)  | discarded at once, file included (under `lock`, and only while it still is the checkpoint this process opened or wrote: one that `ulsp sync` published since stays); the workspace rebuilds from source, its siblings do not notice |
| resolutions or node end unusable                                        | answers still served; integration re-resolves all                                                                                                                                                                                   |
| checkpoint of another root                                              | not used                                                                                                                                                                                                                            |
| a language's extractor version changed (grammar, rules, plugin, engine) | only that language's files re-extract                                                                                                                                                                                               |
| facts missing from an overlay base                                      | the workspace re-integrates; only those files re-parse                                                                                                                                                                              |

## Overlay

A workspace can start from another index, read-only: a linked git worktree from its
main checkout's cache (automatic), any checkout from a snapshot (`--base <dir>`), and a
checkpoint taken over a base keeps following that base on later opens. Facts are keyed
by content hash, so an unchanged file reuses the base's facts and only differing files
parse; the workspace's own segments store only facts the base lacks. Review-at-sha:
`ulsp index snapshot <dir>` (links index, packs and segments) under a live writer, then
`ulsp sync <checkout> --base <dir>`.

## Hygiene

Nothing outside the sweep ever deletes a cache directory, and the sweep deletes
nothing else. Code: `engine/cache/usage.hpp` (the stamp), `engine/cache/sweep.hpp`
(the policy); tests: `engine_cache_usage_test`, `engine_cache_sweep_test`,
`engine_cli_cache_test`, `engine_daemon_process_test`.

**Last use.** Every `WorkspaceIndex` that opens a cache (CLI verb, daemon or runner
load, MCP) reads `last-used` once. Absent, it is written: the root's realpath, device,
inode and birth time (where the platform keeps one). Its **mtime** is the last use —
atime is useless on noatime/relatime mounts. It is touched at most once an hour: on
open, on close (eviction, process exit) and after a checkpoint. A query never
writes it. An overlay base's stamp is touched by whoever reads it.

**A replaced root is never reused.** On open, a stamp naming the same path but a
different device/inode/birth — the directory was deleted and recreated, another repo
was cloned there — discards the index (`load_report().discarded` says so) and the
workspace rebuilds. The stamp keeps the old identity until a checkpoint of the new
tree is written, so a read-only verb in between discards it again rather than
trusting it. Ordinary edits inside a living root are not this: they go through
reconcile on every open, however long the cache sat unused
(`engine_cache_usage_test…ACacheReopenedAfterDaysReconcilesWhatChangedMeanwhile`).
Limit: on a filesystem without birth times, a recycled inode number on the same
device reads as the same tree.

**The sweep** walks `<cache home>/ulsp/` and looks only at entries named like a cache
(16 lowercase hex digits). One goes when

| State      | Condition                                                                   |
| ---------- | --------------------------------------------------------------------------- |
| `orphaned` | the root it records is gone                                                 |
| `replaced` | another tree sits at that path                                              |
| `stale`    | last used more than the TTL ago (`ULSP_CACHE_TTL`, default `7d`, `0` never) |

and only after `flock(writer.lock)` succeeds without waiting; the lock is held
through the delete (everything else first, the lock file last), so no writer starts
mid-delete. A held lock is `in-use`: kept. A cache made before stamps existed ages by
the newest of its directory, `index.ulix` and `ulsp.log` mtimes, and its root comes
from META. A symlink, a non-directory or a directory owned by another uid is
`skipped` with a warning naming the path and the fix — never followed, never
removed. A cache home that is itself a symlink or not ours is one warning and no
sweep. The root's permission errors are never read as "gone".

**When.** Automatically at most once a day per user: the daemon at start and on a
session arriving once a day has passed (an event, not a timer: at rest it still has
nothing to wake for); every CLI verb after its answer (so its own cache was just
stamped). Both share the `.sweep` stamp, claimed under `flock`, so concurrent
processes sweep once. `ULSP_CACHE_TTL=0` turns the automatic sweep off. By hand:
`ulsp cache ls` and `ulsp cache prune [--older-than <dur>] [--dry-run]`
([cli.md](cli.md#cache)). A malformed `ULSP_CACHE_TTL` is a usage error (exit 2).
