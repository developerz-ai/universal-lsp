# graph-lite

A small, fast, dependency-free, embeddable property-graph library. One public
header, one shared library, no server, no query language, no runtime
dependencies.

**The public surface is a C ABI.** Anything with an FFI can embed it — C, C++,
Ruby, JavaScript, Python, Rust, Go — and C++ callers get a header-only ergonomics
layer over the same entry points. The implementation language is C++; the contract is
not, because C++ has no stable ABI across compilers or standard library versions.

> **Status (0.1.0, 2026-12-07): model shipped.** The typed node/edge store ships behind
> the C ABI: stable, never-reused ids, contiguous forward and reverse adjacency,
> typed properties, and native BFS/DFS traversal, plus direction-aware filtered
> any-path and unweighted shortest-path queries. Persistence v1 ships: a pinned
> on-disk format, checked on load and replaced atomically. **CSR store
> (unreleased, next minor):** the storage layout described under
> [Storage](#storage) — a CSR base plus a mutable overlay — is on the main line
> but in no release yet; 0.1.0 ships the run-and-gap store it replaces. Design
> docs date from 2026-08.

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
| id → dense   | A rank bitmap in 1024-id blocks (bits, u32 block rank, u16 per-word rank): one popcount per lookup. Only populated blocks exist, so sparse ids cost blocks, not range.                                                                                                   |
| Degree       | Base slice length plus the node's record adjustment: O(1), and a node whose edges all died is skipped without reading its list.                                                                                                                                          |
| Tags         | Interned to u32 codes; the base keeps a posting list per tag code, the overlay is scanned. Hash indexes bound every probe, chosen colliding keys included (rebuild under a new seed).                                                                                    |
| Properties   | One column per (owner kind, key): a sorted run plus an O(1) pending buffer, or `kind[] + value[]` by owner once 1/8 of owners carry the key. Strings are deduplicated and reference counted.                                                                             |
| Compaction   | Folds overlay and tombstones into a fresh base once the pending work reaches the base's size, or the tombstones half of it — every entity is rebuilt O(1) times amortized, and removals alone trigger it. Built aside, committed by moves: all or nothing.               |
| Property GC  | Writes and erases count as churn; when churn reaches the live cell count the layout is rebuilt from the surviving cells (unused keys dropped, pending merged). O(1) amortized per write.                                                                                 |

Footprint, both directions materialized, properties excluded:

- **Compacted base:** 32 B per node and 40 B per edge, plus a bit per slot for
  tombstones and the rank bitmap. That is the exact, structural cost.
- **Overlay, until the next compaction:** 16 B per added node and 32 B per added
  edge (one row each, with growth slack), plus a 24 B record for every node an
  overlay edge or a removal touched. Records sit in a hash index (~65 B each)
  until 1/16 of the nodes have one, then in an array of 24 B per node. So one
  edge added to a graph of millions costs two records, not millions.
- **Target, not bound:** 32 B/node + 48 B/edge for the whole store with an
  overlay pending. The fixed-seed workload in
  `tests/graph-lite/store_csr_test.cpp` and in the benchmark stays inside it
  (about 95%), but a small graph with a few overlay edges can exceed it, since a
  record and table growth slack are not proportional to the edge count. The
  bound that holds is the one above: the overlay grows to at most the size of
  the base (or 1024 entities, whichever is larger) before compaction folds it.

Numbers: [benchmark.md](benchmark.md).

## Concurrency

v1 is single-writer, many-reader. The concurrency model is nevertheless designed
with eventual concurrent multi-writer support in mind: the callers this library is
built for run many independent processes against one store at once, and a hard
single-writer limit was the specific gap that downstream users of the prior art
called out.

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

Or vendor the directory and `add_subdirectory(graph-lite)`. It configures
standalone, so neither path needs anything else from the repository it currently
lives in.

For external-runtime ABI probes, see [`../../bindings/`](../../bindings/). The
Ruby, Bun, and Python examples there load this shared library directly; they are
reference examples, not supported packages.

## License and versioning

MIT ([`graph-lite/LICENSE`](../../graph-lite/LICENSE)), versioned independently of
the repository that hosts it. Both are deliberate: embedding one header should
never require reasoning about the license or release cadence of anything else.
