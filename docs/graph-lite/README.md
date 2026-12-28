# graph-lite

A small, fast, dependency-free, embeddable property-graph library. One public
header, one shared library, no server, no query language, no runtime
dependencies.

**The public surface is a C ABI.** Anything with an FFI can embed it — C, C++,
Ruby, JavaScript, Python, Rust, Go — and C++ callers get a header-only ergonomics
layer over the same entry points. The implementation language is C++; the contract is
not, because C++ has no stable ABI across compilers or standard library versions.

> **Status: 0.2.** The first release was 0.2.0. It holds the typed node/edge store
> behind the C ABI: stable, never-reused ids, the CSR base + overlay store described under
> [Storage](#storage) with contiguous forward and reverse adjacency, typed
> properties, read-only snapshots, id reservation, all-or-nothing batches,
> embedder-driven compaction, native BFS/DFS traversal with tag-set filters,
> direction-aware filtered any-path and unweighted shortest-path queries,
> whole-graph algorithms ([algorithms.md](algorithms.md)), and persistence format
> v2. Design docs date from 2026-08.

## Why it exists

Embeddable, in-process graph storage is a genuinely unmet need in open source. The
most prominent prior option was abandoned by its maintainers in October 2025,
leaving no actively-maintained, vendor-independent choice. Meanwhile the workloads
that want one — traversal over a few million nodes, at interactive latency, inside
someone else's process — keep being served by a relational engine pretending, and
paying 100× for the pretence (see [traversal](traversal.md)).

graph-lite is the boring answer: flat arrays, native traversal, a file format that
is close enough to the in-memory layout that loading is nearly a read.

## Data model

| Concept | Shape                                                                                       |
| ------- | ------------------------------------------------------------------------------------------- |
| Node    | a stable id, a **type** tag, and arbitrary key/value properties                             |
| Edge    | directed, from one node to another, a **type** tag, and properties                          |
| Type    | an opaque tag the caller defines and names. The library attaches no meaning to any of them. |

That is the whole model. There are no built-in types, no schema, no reserved
names. A caller's domain vocabulary lives entirely in the type tags it chooses;
none of it appears in this library, and that is enforced rather than intended —
see [`../architecture/graph-lite-boundary.md`](../architecture/graph-lite-boundary.md).

Full detail: [data-model.md](data-model.md).

## Operations

- Add and remove nodes and edges.
- Traverse breadth-first or depth-first in forward or reverse direction.
- Bound depth and result counts, with explicit partial-result status.
- Filter node and edge tags during traversal, before a candidate enters its
  worklist.
- Find any admissible path or an unweighted shortest path in either direction,
  with those same tag filters and caller-owned output buffers.
- Distinguish an unreachable live endpoint (`GRAPH_LITE_ERR_NO_PATH`) from a
  successful zero-hop path.
- Filter by tag SETS through an opaque filter handle, accepted by the filtered walk
  and path entry points and by every algorithm.
- Run PageRank (classic or personalized), strongly and weakly connected
  components, label-propagation communities and k-hop reach counts over the
  admitted subgraph: [algorithms.md](algorithms.md).
- Record operations in a batch on any thread and apply them all or nothing;
  freeze a read-only snapshot for concurrent readers ([Concurrency](#concurrency)).

No query language in v1. The programmatic C ABI and C++ wrapper come first; a
declarative layer only once real usage says which queries actually matter. Concrete
walk semantics: [traversal.md](traversal.md).

## Storage

A frozen compressed-sparse-row (CSR) base segment plus a mutable overlay. Nothing
here is ABI: persistence chooses its own format ([persistence.md](persistence.md)).

| Part         | Structure                                                                                                                                                                                                                                                                |
| ------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Base segment | Nodes and edges sorted by id; an entity's dense index is its position. Per direction, `off[N+1]` (u64) into SoA `nbr[]` and `edge[]` (u32 dense indices), filled by a counting sort.                                                                                     |
| Overlay      | Entities added since the last compaction take the next dense indices. Each node's added edges form a FIFO list per direction, headed by a per-node record that also holds its live-degree adjustment. Records exist only for nodes an overlay edge or a removal touched. |
| Removal      | A tombstone bit per dense slot plus a degree adjustment on both endpoints; nothing moves. A removed id answers NOT_FOUND at once; its properties are erased in the same call and their string bytes freed.                                                               |
| Merged read  | Base slice minus tombstones, then the overlay list. Ids are issued ascending, so every adjacency list ascends by edge id with no sort.                                                                                                                                   |
| Late ids     | A batch may add ids reserved before ids already in use. Those go to a small side map; listings that promise ascending ids sort while one exists, and the next compaction restores id order.                                                                              |
| Sharing      | The base segment is immutable and reference-counted: a snapshot copies the overlay, bitmaps and properties, never the CSR arrays.                                                                                                                                        |
| id → dense   | A rank bitmap in 1024-id blocks (bits, u32 block rank, u16 per-word rank): one popcount per lookup. Only populated blocks exist, so sparse ids cost blocks, not range.                                                                                                   |
| Degree       | Base slice length plus the node's record adjustment: O(1), and a node whose edges all died is skipped without reading its list.                                                                                                                                          |
| Tags         | Interned to u32 codes; the base keeps a posting list per tag code, the overlay is scanned. Hash indexes bound every probe, chosen colliding keys included (rebuild under a new seed).                                                                                    |
| Properties   | One column per (owner kind, key): a sorted run plus an O(1) pending buffer, or `kind[] + value[]` by owner once 1/8 of owners carry the key. Strings are deduplicated and reference counted.                                                                             |
| Compaction   | Folds overlay and tombstones into a fresh base once the pending work reaches the base's size, or the tombstones half of it — every entity is rebuilt O(1) times amortized, and removals alone trigger it. Built aside, committed by moves: all or nothing.               |
| Property GC  | Writes and erases count as churn; when churn reaches the live cell count the layout is rebuilt from the surviving cells (unused keys dropped, pending merged). O(1) amortized per write.                                                                                 |

Footprint, both directions materialized, properties excluded:

- **Compacted base:** 24 B per node and 32 B per edge while ids follow each other:
  they are known from the first. Once there is a gap, from a removal or from a
  reserved id that was never used, 8 B more for each node, or each edge, whose kind
  has it. Plus a bit per slot for tombstones and the rank bitmap. That is the exact,
  structural cost.
- **Overlay, until the next compaction:** 16 B per added node and 32 B per added
  edge (one row each, with growth slack), plus a 24 B record for every node an
  overlay edge or a removal touched. Records sit in a hash index (~65 B each)
  until 1/16 of the nodes have one, then in an array of 24 B per node. So one
  edge added to a graph of millions costs two records, not millions.
- **Target, not bound:** 32 B/node + 48 B/edge for the whole store with an
  overlay pending. The fixed-seed workload in
  `tests/graph-lite/store_csr_test.cpp` and in the benchmark stays inside it
  (69% after one batch, 95% after removals), but a small graph with a few overlay edges can exceed it, since a
  record and table growth slack are not proportional to the edge count. The
  bound that holds is the one above: the overlay grows to at most the size of
  the base (or 1024 entities, whichever is larger) before compaction folds it.

Numbers: [benchmark.md](benchmark.md).

## Concurrency

One writer, any number of readers, and parallel batch building — the contract of
[`../architecture/decisions/0008-graph-lite-thread-contract-snapshot-batch.md`](../architecture/decisions/0008-graph-lite-thread-contract-snapshot-batch.md),
declared in `graph-lite/batch.h`:

| Call                                                                                             | Threads                                                                                       |
| ------------------------------------------------------------------------------------------------ | --------------------------------------------------------------------------------------------- |
| Any read on a **snapshot** handle (`graph_lite_snapshot`)                                        | any number, concurrently with the writer, a compactor and each other                          |
| `graph_lite_snapshot`, `graph_lite_reserve_node_ids` / `_edge_ids`, `graph_lite_compaction_debt` | any thread, concurrently with the writer                                                      |
| `graph_lite_compact`                                                                             | any thread the embedder owns, concurrently with the writer; the library never starts a thread |
| Recording a batch (`graph_lite_batch_*` except apply)                                            | any one thread per batch; touches no graph                                                    |
| Everything else on a writable handle — every write, `graph_lite_batch_apply`, and every read     | the single writer; the caller serializes                                                      |

How it holds:

- **Snapshots** are read-only graph handles. Writes through one return
  `GRAPH_LITE_ERR_READ_ONLY`; reads take no lock and see the state frozen at the
  call, however long the snapshot lives — even past its source. Taking one copies
  the overlay, bitmaps and property columns, and shares the immutable base and the
  bytes of string values; calls with no write in between share one handle. A snapshot pins
  its memory until released with `graph_lite_graph_destroy`.
- **The writer's lock.** Each write holds a mutex internal to the graph for its own
  duration; snapshots, reservations and compaction hand-over take it briefly. Reads
  of the writable handle take nothing — they are the writer's.
- **Batches** are built without the graph, over ids from `graph_lite_reserve_*`, then
  applied all or nothing: a refusal at validation or an allocation failure at any
  point leaves the graph as it was and names the refused operation. Batches built
  in parallel may apply in any order; ids reserved earlier but applied later are
  "late" (see Storage) and cost a sort on ascending listings until compaction. A
  batch on an empty graph, or larger than the base, is a bulk build straight into a
  new base.
- **Compaction** runs where the embedder says: `graph_lite_compact` builds the new
  base from a snapshot on the calling thread, without blocking the writer, and
  leaves it for the writer's next write to install — under the lock, replaying
  what was written in between. That install is not proportional to the delta
  alone: it scans every slot the snapshot had and allocates node and edge remaps
  for the whole graph, then remaps the property columns, even when nothing was
  written in between. Budget it as writer latency linear in the graph (~20 ms at
  1M nodes / 5M edges, [benchmark.md](benchmark.md)). A build is not queued when
  the writer has replaced the base since its snapshot, or a build of a newer state
  is queued already. Installing on the compactor's thread would race the writer's
  own reads, so it never does. `graph_lite_compaction_debt` reports pending work over base
  size; the writer still compacts on its own at 1.0 (or at tombstones reaching half
  the base).

Multi-writer storage is deliberately not offered: batches built in parallel and
applied serially give an indexer its parallelism without lock-free storage.

## Correctness posture

Silent corruption is the worst thing an embedded storage engine can do — it fails
the one promise that makes embedding acceptable. So the persistence layer gets
disproportionate testing investment relative to the traversal algorithms:

- Fuzzing the reader against malformed and truncated files.
- Crash-consistency testing: interrupt a write at every offset, reopen, assert the
  store is either the old state or the new one and never a third thing.
- The suite is expressed purely in the generic node/edge vocabulary above.

## The surface

| Header           | For              | Is                                                                                                      |
| ---------------- | ---------------- | ------------------------------------------------------------------------------------------------------- |
| `graph-lite.h`   | C, and every FFI | **The contract.** C linkage, opaque handles, integer status codes, caller-owned buffers, additive only. |
| `graph-lite.hpp` | C++              | Header-only ergonomics over the C header. Exports no entry point of its own.                            |

`graph-lite.h` is an umbrella over `graph-lite/{core,props,walk,persist,batch,algo}.h`,
split by area so each stays reviewable. Embedders include only `graph-lite.h` (and
C++ callers only `graph-lite.hpp`); the sub-headers are an implementation detail of
the umbrella and install beside it.

Rules the C surface holds to — no caller-visible type from the implementation
language, opaque handles rather than published struct layouts, a distinct status
code per failure a caller must distinguish, explicit buffer ownership, and no
callback into the caller's runtime on a hot path. Full rationale:
[`../architecture/decisions/0004-graph-lite-c-abi.md`](../architecture/decisions/0004-graph-lite-c-abi.md).

The claim is tested rather than asserted: `tests/graph-lite/c_abi_test.c` is
compiled **as C** and linked into the suite, so a header that stops being
C-compatible fails the build instead of failing an embedder.

## Embedding

```bash
cmake -S graph-lite -B build/graph-lite -G Ninja
cmake --build build/graph-lite
```

Or vendor the directory and `add_subdirectory(graph-lite)`, in a project that enables
C++ as well as its own language. Neither path needs anything else from the repository
it currently lives in.

Wrappers for Python, Ruby, JavaScript (Bun) and Rust are in
[`../../bindings/`](../../bindings/) and load this shared library directly; see
[bindings.md](bindings.md). They are tested in CI, not yet published to a registry.

## License and versioning

MIT ([`graph-lite/LICENSE`](../../graph-lite/LICENSE)), versioned independently of
the repository that hosts it. Both are deliberate: embedding one header should
never require reasoning about the license or release cadence of anything else.
