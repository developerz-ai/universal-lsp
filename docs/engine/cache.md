# The engine cache

Where a workspace's index persists between processes, and how a warm start uses
it. Location and marker are [ADR 0014](../architecture/decisions/0014-engine-cache-location-and-index-marker.md);
code is `engine/src/cache/` and `engine/src/index/workspace_index.cpp`.

## Layout

```
$XDG_CACHE_HOME/ulsp/<xxh3-64(realpath root)>-<ulsp version>-f<ulix_format>/     0700, owner-checked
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

**Each version of ulsp has a cache of its own.** Nothing in a cache outlives the version that
wrote it: every language's extractor version hashes it. In one shared directory, two versions on
one repository (a daemon not restarted since the upgrade, an editor that pins an older binary, a
rollback) would rebuild each other's index at every start. `ulix_format` is in the name for two
builds of one version, a development tree beside a release. An engine from before 1.0 wrote
`<hash>/` and its sweep looks at no other name, so it neither reads nor removes these.
Code: `engine/cache/location.hpp`; tests: `engine_cache_sweep_test CacheLocation.*`,
`engine_cli_cache_test …TwoVersionsOnOneRepositoryLeaveEachOthersIndexAlone`.

Four things hold for every version, because each one sweeps the others' caches: the name, that
`last-used` says whose workspace it is and since when, that `writer.lock` is held while the
cache is in use, and that nothing needs the directory once it is unlocked and unused.

**What was piped in moves along.** `history/` (co-change, blame, profiles) cannot be built again
from the source, so a cache that has none starts with a copy of the newest one another version
keeps for the same tree. Code: `History::carry_over`; test: `engine_exports_history_test
ExportsHistory.AnUpgradeKeepsWhatWasPipedIn`.

`index.ulix` is a section table with an XXH3 checksum per section, verified eagerly
on open (same principles as graph-lite's format, separate code — the boundary). The
large sections (VIEW, SEARCH, RESOLVE) live in packs; index.ulix's PACKS section names
each one's chunks (pack, offset, length, XXH3-128), verified before the body is used.
Sections:

| Section            | Holds                                                                                      | Read by                     |
| ------------------ | ------------------------------------------------------------------------------------------ | --------------------------- |
| META, LANGS        | engine version, root, epoch, sequence, graph node end, complete, base; extractor versions  | every open                  |
| FILES              | path, stat, content hash, verified time                                                    | reconcile (no-op `sync`)    |
| FACTS              | the facts segments this checkpoint names, with their keys                                  | answers                     |
| RECORDS            | path → facts key, graph node ids                                                           | answers                     |
| KEYWORD_TARGETS    | Python keyword-label reference rows, each with its callee's node id and parameter row      | navigation                  |
| PROVEN_REFS        | what each reference of a name in a function is proven to mean, where not all mean the same | navigation, rename          |
| TRUSTED_REFS       | Python reference rows whose certain edge counts a write on an unknown object for nothing   | rename, `edit_symbol`       |
| VIEW (29 sections) | the read model: symbol table columns, strings, row/node maps, query-graph adjacency        | answers, **zero-copy mmap** |
| SEARCH             | the search index (trigram, prefix, BM25 postings) of exactly that read model               | `search`, `symbol`          |
| RESOLVE            | per source file: import resolutions, resolved edges, consulted names, import stems         | going live (integrating)    |
| PACKS              | the packs, and every packed section's chunks                                               | every open                  |

A segment file is a ulix container too (one section of encoded `FileFacts`, each
column delta + varint encoded: `engine/cache/column_codec.hpp`; RESOLVE's columns
and RECORDS' node ids too). An empty string reference is one byte, a one-line range
implies its end column, a reference's context, receiver typing and path flag share a
byte. SEARCH stores BM25 postings as row gaps and prefix keys as shared prefixes.
An entry's header, beside its key, has the words of the file's code, a Bloom filter of one byte
a word (`analysis/extract/code_words.hpp`), as they are: a scan for a name asks every file's
and decodes no body for it.
After the docs it has where the file's comments and strings are (`analysis/extract/prose.hpp`),
some 3 bytes for each: that a name stands in a comment is most of what such a scan would parse a
file to find out. Rust and pages have none.
Facts bodies, SEARCH, RESOLVE and index.ulix's FILES, RECORDS, KEYWORD_TARGETS,
PROVEN_REFS and TRUSTED_REFS are cold blocks (`engine/cache/cold_block.hpp`): one Zstandard frame
each (level 3) when it shrinks them. FILES and RECORDS spell every path, and RECORDS a content hash twice:
a third of their size as a frame. Their payloads decode when an open, a query or the
resolver needs them. VIEW remains mapped directly from its 8-byte-aligned pack chunks.
A format change bumps `ulix_format`, which starts a new cache. That number is all that tells
one layout from another, so the bytes of a fixed checkpoint are pinned beside it
(`engine_cache_test CacheLayout.ChangesOnlyWithItsFormatNumber`).

**Stored once.** What a reader can work out from another column is not a column: a row's
graph node id is its dense node's, which definition of its file a row is follows from the
file's first row, and a node that stands for a row says that row and not its file too.
The doc comments of a file's definitions are beside its facts, compressed for the file, and
read when an answer or the search index asks (`analysis::index::DocHeads`).
A definition's body and signature hashes are in its file's FACTS
entry (the digests), not in VIEW columns as well: the symbol diff is their one reader
and decodes the digests of the files it compares (`engine_cache_test
…ASymbolDiffAfterAWarmStartReadsTheHashesFromTheFilesDigests`). 16 bytes a symbol. A
signature hash that equals the body's, and a shape of 0, are left out: told by comparing the
numbers when they are written, never by a rule of when they should be equal
(`engine_cache_test DigestCodec`).

VIEW stores the graph as one CSR offset array and one array of packed records per
direction, and each record array starts with its records' byte width. A reader maps both
and decodes individual records while traversing. A live edit overrides the
affected adjacency rows in copy-on-write pages and leaves the original offsets mapped.

**A set of candidates is stored once** (`engine/index/candidate_sets.hpp`). Whoever uses a
name that 24 classes define has a candidate edge to each of the 24
([ADR 0010](../architecture/decisions/0010-uncertain-resolution-candidate-edges.md)), and a
common name has thousands of users. On django 258,132 of 414,972 edges are candidates, and
3,721 different sets hold them all. So a node's records are its edges without candidates, then
the numbers of the sets it is in; a set has its targets once, its sources once and the candidate
count once. `QueryGraph::out` and `in` put the edges back for the node that is read, in the order
the graph keeps, and nothing else leaves the mapping. Adopting a checkpoint checks each record,
member and row, that a node names no set twice (so what one node can allocate stays within the
file's size) and that a set's members are the nodes that name it. RESOLVE has its candidate edges
the same way, in its own table of sets of at most 1024 targets. Tests:
`engine_candidate_sets_test`.

**No graph file.** The committer's graph-lite graph is derived data: its nodes are the
records' node ids, its edges the resolutions. Storing it cost 40-50% of the cache
(197 MB of 471 MB on developerz.ai, most of it a property record per edge), so a
process that goes live has the nodes and edges a change touches put into one, from the read
model (`analysis::graph::SavedGraph`). META keeps the graph's node end — one past the largest node id it ever issued
— so a rebuilt graph never issues a dead node's id again
(`engine_incremental_test…ARestoredGraphNeverReusesANodeId`). Provenance and candidate
counts live in the edge's tag (`analysis/graph/vocabulary.hpp`), not in properties.

## Checkpoint — incremental

The CLI verbs `init`/`sync`/`settle` checkpoint when they finish. A long-lived process
(daemon, runner mode) follows one cadence, `WorkspaceIndex::tend_checkpoint`, which its
host asks for between requests: at once when the index first
becomes complete while the cache on disk is not (readers and reloads start from there),
otherwise at most every 5 minutes while dirty — counted from the last checkpoint written
or loaded warm — and on eviction and shutdown. Never per edit: a checkpoint encodes every
resolution and may rebuild the search, and an agent's edit storm paid that for every write
(the soak's RSS slope; `engine_mcp_memory_test` holds it). Readers lose nothing by
it: they integrate disk changes themselves (ADR 0015).

**No request waits for one** ([ADR 0032](../architecture/decisions/0032-whole-index-work-behind-answers.md)).
It runs as a job (`WorkspaceIndex::CheckpointJob`): the owner notes the file table, the
epoch and the packs; the committer hands over the read model and the resolutions, 128
files at a time, so a commit waits for one slice at most; the rest — compaction, search,
encoding, writing — works on what cannot change any more, on the bulk pool. A commit that
comes while the committer is still being read calls the job off, since the resolutions
would be of another index than the model; it begins again after 30 s. Closing an
index waits for the job under way and writes what came after it. Until the first is
written, a CLI verb there finds no index and says that a running ulsp is still building
it, instead of asking for `ulsp init`. Tests:
`engine_checkpoint_job_test`, `engine_daemon_stale_answers_test`. A checkpoint writes:

- **facts**: only facts no segment named by the previous checkpoint holds, as one new
  `facts-<seq>.ulf` (a 1-file edit: ~10 KB). Once more than half the named keys are
  dead, the live facts are rewritten into one segment and the old ones go. Once 64 of them are
  under 64 KiB, those go into the new one: 300 saves of files of django left 302 segments to open
  at every start (`engine_facts_parts_test …ManySavesDoNotLeaveAFileEach`).
- **packs**: only chunks no named pack holds, streamed into one new `pack-<seq>.ulp`.
  A read-model column is one chunk per copy-on-write segment (4096 rows), so an edit
  rewrites the segments it touched — the tail and a tombstone — not the column; other
  sections are one chunk each, reused when their bytes did not change. RESOLVE is
  carried over without decoding while the committer is not live. After a change the part of a
  file that was not resolved again is copied, its numbers rewritten when files came or went
  (`cache::ResolutionEncoder`, `engine_stored_resolutions_test`), until a quarter of the section's
  strings is of nobody; the graph's edges are copied the same way, by node
  (`QueryGraph::packed`). SEARCH is carried over
  while at most 8192 rows were appended since it was saved: it says how many rows its
  table had, and whoever loads it indexes the ones after them itself. Past half dead, the
  live chunks are rewritten into one pack.
- **index.ulix**: rewritten — small now (file table, records, Merkle tree, pack
  index: 10 MB on developerz.ai). The read model is written compacted when more
  than 5% of it is tombstones, and the process that writes it goes on from the
  compacted one if nothing was committed meanwhile, with the search mapped from the
  pack it has just written (`cache::map_search`, by its checksum), not a copy in its heap.

Order makes a crash harmless: new segments and packs under new names,
then `index.ulix` atomically replaced to name them, then files no index names are
removed. Nothing is assembled in memory: sections stream into the pack as they are
encoded. Pinned by `engine_killed_checkpoint_test`, which kills a process before each
step of each file (`facts`, `pack`, `write`, `write-half`, `fsync`, `rename`, `cleanup`),
`engine_cache_test`, `engine_pack_store_test` and `engine_read_model_test`.
No WAL: the source tree is the log.

A segment or a pack is kept only while it is the very file that this process wrote or opened, by
inode, size and time (`core::still_is`). The numbers in the names start over in a directory that
was deleted, so another process may have given the same name to a file as long.

### When the disk or the directory fails

| What happens                                                                    | What it costs                                                                                                                                                                                                                                               | Held by                                                      |
| ------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------ |
| Full disk, quota, short write                                                   | That checkpoint. The one before stays, and what the failed one had written is removed. A daemon tries again without being asked: after 30 s, then after twice as long each time, up to 5 minutes. `status` says why it could not                            | `engine_cache_failure_test`, `engine_lost_cache_test`        |
| The directory is deleted under a running process (`rm -rf ~/.cache`)            | Nothing. What the index knows is in memory or mapped. A daemon notices at its next tick, takes the writer's lock on the new file and saves the index at once, or as soon as a full disk allows; when another process was there first it goes on as a reader | `engine_lost_cache_test`, `engine_daemon_deleted_cache_test` |
| Some of its files are deleted (a cleaner that goes by age)                      | `index.ulix` is written again at the next tick, what the others held with the next checkpoint. A process that starts before that finds an index with a part missing, and builds a new one                                                                   | `engine_lost_cache_test`, `engine_daemon_deleted_cache_test` |
| Read-only, with an index in it                                                  | Questions are answered. The last use is not noted. What writes (`init`, `sync`, a server) says why it cannot, and how to go on                                                                                                                              | `engine_cache_usage_test`, `engine_cli_first_minutes_test`   |
| A part of a file cannot be read back (a bad sector, a file server that lost it) | An index built anew, as for one that fails its checksum: `core::MappedFile::readable` asks for the pages before they are read (Linux 5.14)                                                                                                                  | `engine_unreadable_cache_test`                               |
| A filesystem without locks (some network and FUSE mounts)                       | An error that names it: set `XDG_CACHE_HOME` to a local disk. Nobody could be the one writer there                                                                                                                                                          | nothing: no such mount here                                  |

Not covered: a page that is lost while the file is in use, because another program cuts the file
short in place, a file server takes it away (`ESTALE`) or the disk fails under it, ends the process
that reads it (`SIGBUS`). The next one asks for the pages before it reads them and builds the index
anew; before Linux 5.14, and on macOS and Windows, it cannot ask. ulsp cuts none short: it writes a
file once, under a name of its own, and removes it. Not so the files
of a repository, which are [read and never mapped](filesystem-changes.md#a-file-that-is-saved-while-it-is-read).

Known, and not tested: each write also holds `lock` for its own length, which keeps two writers of one
moment apart. Where that file is deleted in the middle of a write (`rm -rf` once more), and another ulsp
starts then, both write at once and may give their files the same names. A reader compares what it reads
with the keys and checksums that `index.ulix` has, so the cost should be an index built anew.

### Before the first checkpoint

A checkpoint comes when an index is done, so a first `ulsp init` that a time limit cut left
nothing, and the next one was cut at the same place. Extraction is nine tenths of a cold index
and content-addressed, so it is durable as it goes (`cache::FactsParts`,
`engine/cache/facts_parts.hpp`): a batch of more than 256 files writes a facts segment for each
512 files extracted, or 4 MiB of parsed source, and one for the rest when all are read. These are
`facts-<seq>.ulf` like any other, and no index names them yet.

- **The records go on with what is on disk** (`FactsParts::write`), as after a warm start: the
  decoded facts of a part's files are let go as soon as it is written, and are never in memory for
  all files at once. The resolver keeps each file's surface and decodes the rest for one file at a
  time; a file beside another of the same bytes keeps its own. Without a cache directory, or on a
  disk that refuses a part, they stay in memory. Guard:
  `FactsPartsTest.AnIndexOfManyFilesHoldsNoFactsThatAreOnDisk`.
- **Nobody kills it:** the checkpoint names them, and writes no fact a second time. The work is
  the same, on the extraction's threads instead of one at the end.
- **Something does:** the next index that has a large batch to extract, also one that has a
  checkpoint (a branch switch, cut), reads the segments its index does not name
  (`WorkspaceIndex::take_up_parts`), and parses the files whose content and extractor version are
  in none. A kill costs the files since the last part, and the commit if it came to that:
  resolving starts over, it is not stored in parts.
- **Never a wrong answer:** a segment no index vouches for is used whole or not at all. Its
  checksums must be right, and every entry is decoded once before any is used; the next
  checkpoint removes the others. A write that was cut has another name (`.tmp`).
  `ulsp index --rebuild`, and an index that has discarded its cache, take nothing from one.
- **A disk that refuses a part** costs the parts, with a line in the log; the checkpoint says
  what is wrong.

Pinned by `engine_facts_parts_test`, with a kill at each step of a part (`part`, `write`,
`write-half`, `fsync`, `rename`).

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
4. Going live (the first integration, or `prepare_live()` in the background: the host
   of a cache writer calls it as soon as the workspace is loaded): decode RESOLVE's frame and
   index its strings, the rows of each name and the files that consulted it, and attach the
   resolver and the graph to that ([ADR 0034](../architecture/decisions/0034-a-change-starts-from-what-was-saved.md)).
   No file is read and no graph is built, but for the languages whose files are found by no name
   of theirs. Then a change reads the files it comes by, and re-resolves only its dependents
   (`engine_incremental_test` pins the counters, `analysis_saved_files_test` the files read).
   Resolutions that do not fit (a node id at or past the saved node end, a count that disagrees)
   are logged and every file is re-resolved from the records, also when that shows only at a file
   a later change reads.

Until a change is integrated, every answer carries the pending files.

## After an update

Nothing in a cache outlives its version, so an update leaves each repository without an index, and
since 1.1.0 [updates come by themselves](distribution.md#automatic-updates). A repository with an
index of another version was indexed because its owner wanted that, so the new version builds its
own without being asked again (`cache::index_before_update`): a session from `initialized` on
([mcp.md](mcp.md#the-index-behind-the-tools)), a question on the command line before it answers
([cli.md](cli.md#after-an-update)). An index of another tree at the same path, by the
[stamp](#hygiene), is no consent. Nor is one of a home directory, which 1.2.0 indexed for every
agent opened there: it is [no project](cli.md#which-repository) until it says so.

The other version's cache is not read, for each of its files would have to be proven the same
([ADR 0014](../architecture/decisions/0014-engine-cache-location-and-index-marker.md)), and not
deleted: a rollback within the day finds it as it was, then the sweep takes it as `superseded`.
Nor would it save much to take over the facts of files that did not change: 9 of the 12 releases up to
1.4.0 changed what is extracted, a grammar, a query, a plugin or the extractor, and all of 1.2 to 1.4.
Only piped-in history is copied. Tests: `engine_cli_update_test`, `engine_mcp_update_test`.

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
| bad magic, format, size, any checksum, inconsistent view                | discarded with the reason logged; full rebuild. A `sync` that finds no file changed does not decode the index, so it does not find this: the next question does, and names `ulsp init`                                              |
| an entry that does not decode, met while serving (checksums are right)  | discarded at once, file included (under `lock`, and only while it still is the checkpoint this process opened or wrote: one that `ulsp sync` published since stays); the workspace rebuilds from source, its siblings do not notice |
| resolutions or node end unusable                                        | answers still served; integration re-resolves all                                                                                                                                                                                   |
| checkpoint of another root                                              | not used                                                                                                                                                                                                                            |
| a language's extractor version changed (grammar, rules, plugin, engine) | only that language's files re-extract                                                                                                                                                                                               |
| a facts segment no index names, damaged or not decodable                | left alone: its files are parsed                                                                                                                                                                                                    |
| facts missing from an overlay base                                      | the workspace re-integrates; only those files re-parse                                                                                                                                                                              |

## Overlay

A workspace can start from another index, read-only: a checkout without one from another
checkout of the same repository (automatic), any checkout from a snapshot (`--base <dir>`),
and a checkpoint taken over a base keeps following that base on later opens. Facts are keyed
by content hash, so an unchanged file reuses the base's facts and only differing files
parse; the workspace's own segments store only facts the base lacks. Review-at-sha:
`ulsp index snapshot <dir>` (links index, packs and segments) under a live writer, then
`ulsp sync <checkout> --base <dir>`. A snapshot that is killed leaves no index there, and the next one
into the same directory takes away what it did leave. On a filesystem without locks it cannot tell
that from one that is being made, and takes an empty directory only.

**Which checkout** (`cache::default_base_dir`). The candidates are the main checkout and every
linked worktree git lists that is still on disk, with a complete index of the same directory;
a bare repository has no main checkout, and its worktrees start from each other. The nearest
wins: at the same commit (HEAD, read without git), then the main checkout, then the index
written last, then by path. A linked worktree whose index itself lies over a base is not a
candidate: all stand on one index, so no chain grows and no two stand on one another.

**A base is only a start.** The disk is walked against its file table, and a file this
checkout does not have is taken out before anything is answered
(`WorkspaceIndex::drop_gone`), however long the rest of the backlog is. A base that is
damaged is passed over for the next one. One that is gone later (its worktree was removed,
its cache swept) costs a parse of the files whose facts only it held; the next checkpoint
then stands on another base, or on its own. `ulsp index --rebuild` takes nothing from one.
Tests: `engine_worktree_test`, `engine_cli_worktree_test`, `engine_daemon_worktree_base_test`.

## Hygiene

Nothing outside the sweep ever deletes a cache directory, and the sweep deletes
nothing else. Code: `engine/cache/usage.hpp` (the stamp), `engine/cache/sweep.hpp`
(the policy); tests: `engine_cache_usage_test`, `engine_cache_sweep_test`,
`engine_cli_cache_test`, `engine_daemon_process_test`.

**Last use.** Every `WorkspaceIndex` that opens a cache (CLI verb, daemon or runner
load, MCP) reads `last-used` once. Absent, it is written: the root's realpath, device,
inode and birth time (where the platform keeps one). When it cannot be (a full disk), or a
cleaner takes it later, the next checkpoint writes it. Its **mtime** is the last use —
atime is useless on noatime/relatime mounts. It is touched at most once an hour: on
open, on close (eviction, process exit) and after a checkpoint. A query never
writes it. An overlay base's stamp is touched by whoever reads it.

**A replaced root is never reused.** On open, a stamp naming the same path but a
different inode or birth — the directory was deleted and recreated, another repo
was cloned there — discards the index (`load_report().discarded` says so) and the
workspace rebuilds. The stamp keeps the old identity until a checkpoint of the new
tree is written, so a read-only verb in between discards it again rather than
trusting it. Ordinary edits inside a living root are not this: they go through
reconcile on every open, however long the cache sat unused
(`engine_cache_usage_test…ACacheReopenedAfterDaysReconcilesWhatChangedMeanwhile`).
Limit: on a filesystem without birth times, a recycled inode number reads as the same
tree, and reconcile alone tells what changed.

The device is written and not compared (`cache::same_tree`). btrfs, NFS, overlay and every
other mount without a disk of its own get a number in the order they are mounted: after a
reboot, and on a second machine that shares the home, the same directory has another one.
Versions before 1.4 took that for another tree, rebuilt the index, and swept the cache.

**The sweep** walks `<cache home>/ulsp/` and looks only at entries named like a cache,
whichever version wrote them. One goes when

| State        | Condition                                                                                        |
| ------------ | ------------------------------------------------------------------------------------------------ |
| `orphaned`   | the root it records is gone                                                                      |
| `replaced`   | another tree sits at that path                                                                   |
| `stale`      | last used more than the TTL ago (`ULSP_CACHE_TTL`, default `7d`, `0` never)                      |
| `superseded` | unused for a day, while another version's cache of the same workspace was used since (TTL not 0) |

`superseded` is what an upgrade leaves: without it every patch release would hold a second index
of every repository for a week. Two versions in daily use beside each other both stay. Size decides
nothing: there is no budget on the cache home.

and only after `flock(writer.lock)` succeeds without waiting; the lock is held
through the delete (everything else first, the lock file last), so no writer starts
mid-delete. A held lock is `in-use`: kept. A cache made before stamps existed ages by
the newest of its directory, `index.ulix` and `ulsp.log` mtimes, and its root comes
from META. A symlink, a non-directory or a directory owned by another uid is
`skipped` with a warning naming the path and the fix — never followed, never
removed. A cache home that is itself a symlink or not ours is one warning and no
sweep. The root's permission errors are never read as "gone".

A last use in the future is of a clock that was wrong, and says nothing of when it was. The sweep sets
it to its own time, or to the last use it knows of another version's cache of that workspace: neither
of the two is then left behind until one of them is used again.

**When.** Automatically at most once a day per user: the daemon at start and on a
session arriving once a day has passed (an event, not a timer: at rest it still has
nothing to wake for); every CLI verb after its answer (so its own cache was just
stamped). Both share the `.sweep` stamp, claimed under `flock`, so concurrent
processes sweep once. `ULSP_CACHE_TTL=0` turns the automatic sweep off. By hand:
`ulsp cache ls` and `ulsp cache prune [--older-than <dur>] [--dry-run]`
([cli.md](cli.md#reference)). A malformed `ULSP_CACHE_TTL` is a usage error (exit 2).
