# The engine cache

Where a workspace's index persists between processes, and how a warm start uses
it. Location and marker are [ADR 0014](../architecture/decisions/0014-engine-cache-location-and-index-marker.md);
code is `engine/src/cache/` and `engine/src/index/workspace_index.cpp`.

## Layout

```
$XDG_CACHE_HOME/ulsp/<xxh3-64(realpath root)>/     0700, owner-checked
  index.ulix        the container (below); written last, atomically
  graph-<seq>.bin   the graph, graph_lite_save (v1 today; v2 when #64 lands)
  lock              flock'd by a checkpoint writer
  writer.lock       flock'd for life by the one process that writes this cache (ADR 0015)
  ulsp.log          rotating, size-capped

<root>/.ulsp/index.json   the marker dz stats — a contract (ADR 0014)
<root>/.ulsp/.gitignore   "*"
```

`index.ulix` is a section table with an XXH3 checksum per section, verified eagerly
on open (same principles as graph-lite's format, separate code — the boundary).
Sections: META (engine version, root, epoch, sequence, graph file, complete, base),
LANGS (extractor version per language), FILES (path, stat, content hash, verified
time), EXTRACTED (FileFacts + text digests, one per distinct content), RECORDS
(path → facts key, graph node ids: the key→node-id map), RANK (PageRank by node),
MERKLE (directory tree of content hashes). The layout is not a contract: a format
change bumps `ulix_format` and old caches rebuild.

## Checkpoint

After `init`/`sync`/`settle`, every 5 minutes while dirty (`maybe_checkpoint`), and on
shutdown. Order makes a crash harmless: the graph is saved under a new
`graph-<seq>.bin`, then `index.ulix` is atomically replaced to name it, then older
graph files go. Pinned by `engine_cache_test.CacheTest.ACrashAtEveryCheckpointStep…`.
No WAL: the source tree is the log.

## Warm start

1. Open: map `index.ulix`, verify every checksum, decode META, LANGS, FILES (ms).
2. Reconcile: walk the disk against FILES' stat triples; only moved files are
   rehashed. A no-op `sync` stops here — it never decodes facts or the graph.
3. Answers (`load_answers`): decode EXTRACTED/RECORDS/RANK, load the graph,
   publish a snapshot. Until it is integrated, every answer carries the pending files.

## Invalidation — never a wrong answer

| Condition                                                               | Effect                                         |
| ----------------------------------------------------------------------- | ---------------------------------------------- |
| bad magic, format, size, any checksum, graph                            | discarded with the reason logged; full rebuild |
| checkpoint of another root                                              | not used                                       |
| a language's extractor version changed (grammar, rules, plugin, engine) | only that language's files re-extract          |
| facts missing from an overlay base                                      | those files re-extract                         |

## Overlay

A workspace can start from another index, read-only: a linked git worktree from its
main checkout's cache (automatic), any checkout from a snapshot (`--base <dir>`).
Facts are keyed by content hash, so an unchanged file reuses the base's facts and
only differing files parse; the workspace's own checkpoint stores only facts the
base lacks. Review-at-sha: `ulsp index snapshot <dir>` under a live writer, then
`ulsp sync <checkout> --base <dir>`.
