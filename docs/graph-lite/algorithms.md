# Algorithms

> New in 0.2.0 (unreleased) through `graph-lite/algo.h` (included by `graph-lite.h`) and the
> C++ helpers in `graph-lite/algorithms.hpp` (included by `graph-lite.hpp`).

Whole-graph computations over the subgraph a filter admits. They are generic graph
algorithms: what a node, an edge or a score _means_ is the caller's business.

## Common contract

| Aspect         | Rule                                                                                                                                                                                                                                                                                                                                                  |
| -------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Input          | The live nodes whose tag the filter admits, and the admitted-tag edges between two such nodes. `NULL` filter: everything. Parallel edges count once each; self-loops are edges.                                                                                                                                                                       |
| Output         | Caller buffers indexed alike: `ids[i]` ascending, `values[i]` for that node. `*out_count` is the admitted node count, written on `OK` and on `BUFFER_TOO_SMALL` only.                                                                                                                                                                                 |
| Size query     | Capacity 0 with `NULL` buffers answers `BUFFER_TOO_SMALL` (or `OK` for an empty subgraph) with the count, computing nothing and building no node tables. A short capacity is `BUFFER_TOO_SMALL` before any work. `NULL` buffers with capacity > 0 are `INVALID_ARGUMENT`.                                                                             |
| Labels         | Components are named by the smallest id in the group. Communities are named by a group identifier: some node's id, not necessarily a member's (a node can adopt a neighbour's label while that neighbour moves on). Labels never depend on visit order.                                                                                               |
| Determinism    | Single-threaded, fixed visit order, fixed summation order (a node's incoming edges ascending by edge id, whatever state the store is in): the same handle state gives bit-identical output on every run and on every thread.                                                                                                                          |
| Concurrency    | Reads only. Run them on a snapshot (`graph_lite_snapshot`) to compute beside a writer; any number may run at once.                                                                                                                                                                                                                                    |
| Failures       | `OUT_OF_MEMORY` on allocation failure. Any status but `OK` and `BUFFER_TOO_SMALL` writes nothing: not the buffers, not `*out_count`, not the optional counts.                                                                                                                                                                                         |
| Implementation | The admitted subgraph is copied once into compact CSR over local indices in id order (`src/subgraph.cpp`), each direction an algorithm reads, and only those, from the adjacency the store already holds; a freshly compacted, unfiltered graph copies the base's arrays wholesale. Iterative algorithms then run on tight arrays with no tombstones. |

## Entry points

| Entry point                    | Computes                                                                                                                                                                                                                                                                                                                                                                                                                    |
| ------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `graph_lite_pagerank`          | Power iteration pulling along incoming edges, computed in double and rounded to f32 scores once, on output. `damping` in [0, 1), stop after `max_iterations` or once a round's L1 change ≤ `tolerance`. Teleport is uniform, or uniform over a seed set (personalized; seeds must be admitted, duplicates count once). Mass of nodes without admitted out-edges is spread by the teleport distribution, so scores sum to 1. |
| `graph_lite_scc`               | Strongly connected components by Tarjan's algorithm with an explicit frame stack: a million-node path costs heap, never stack. Optional component count.                                                                                                                                                                                                                                                                    |
| `graph_lite_wcc`               | Weakly connected components (direction ignored) by union-find with path halving and union by size. Optional component count.                                                                                                                                                                                                                                                                                                |
| `graph_lite_label_propagation` | Communities. Each node starts with its own id as label; rounds visit nodes in ascending id order and adopt the label most frequent among neighbours — out and in edges, so an edge votes once from each end and a self-loop twice — ties to the smallest label. Stops on a round without change or after `max_iterations`. Optional count.                                                                                  |
| `graph_lite_k_hop_count`       | Per start, the distinct admitted nodes reachable in 1..`max_hops` steps along a direction, the start excluded (`UINT32_MAX`: unbounded). Starts bypass the node filter, as walks do. Bounded counts walk the store directly; unbounded reach on a graph of 4096+ node slots runs a direction-optimizing BFS over the copied CSR.                                                                                            |

Deferred until a consumer needs them: Leiden communities, betweenness, k-shortest
paths (Yen).

## Kernels shared with the walks

- **Visited sets** (`src/visited.hpp`): a small open-addressing map until the
  walk has touched 1/64 of the node slots — on a graph of fewer than 4096 slots,
  throughout — then one presence bit per slot, plus
  4096-slot pages of `u32` values allocated when a value first lands in each. Bytes
  follow the walk, never the graph's size.
- **Lookahead.** A breadth-first walk knows the nodes it will expand next, so it
  prefetches their offsets and slices a few queue entries ahead (`src/prefetch.hpp`)
  — both ends of each: a node's two offsets straddle a cache line one time in
  eight, and a slice of five neighbours crosses one about one time in three. PageRank does the
  same along its incoming lists: the share an edge will read a few dozen entries
  from now is already known.
- **Unfiltered breadth-first step.** Where nothing can refuse a candidate but
  having been met — no filter, no limit — and one array holds the node's whole
  adjacency, each neighbour is written to the queue first and kept only if its
  visited bit was clear: no branch per edge. Every other case takes the general
  step; the order is the same.
- **Large pages** (`src/huge_pages.hpp`). Arrays of 4 MiB and more — a base being
  built, a batch's rows, an algorithm's copies and state, a walk's queue — are
  asked for on 2 MiB pages where the system offers them (Linux transparent huge
  pages, `madvise`). A hint only: without it everything reads the same, slower
  where page faults and TLB misses were the cost.
- **Direction-optimizing BFS** (Beamer et al.): top-down while the frontier is
  small, bottom-up — each unvisited node scans its parents for one in the
  frontier — once the frontier's edges exceed 1/14 of the unexplored ones; back to
  top-down when the frontier falls under N/24 nodes. It needs the reverse
  adjacency, which the store materializes anyway. Used for unbounded reach counts
  only: traversal output promises adjacency order within a depth
  ([traversal.md](traversal.md)), which a bottom-up step does not produce.
- **Bidirectional BFS** answers `graph_lite_shortest_path` and
  `graph_lite_any_path`: both ends grow a level at a time, the smaller frontier
  first, and the first level that meets is scanned whole for the shortest meet.
- **Filters** compile per call into one byte per stored tag code, so the per-edge
  test is one indexed load.

Numbers: [benchmark.md](benchmark.md).
