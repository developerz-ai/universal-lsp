# 05 — graph-lite: traversal kernels + generic graph algorithms

> Part of [overview.md](overview.md). Depends on: 02, 04 (header split). Blocks: 11, 13, 21.
> Owner agent: `graph-lite-dev`. Area: `graph-lite/src/traversal.cpp`, new `src/algo_*.cpp`, `graph-lite/include/graph-lite/algo.h`.

**Vocabulary ban applies** (see [02](02-graph-lite-csr-storage.md)). PageRank,
SCC, communities are generic — never describe them as "ranking symbols" or
"finding dead code" inside graph-lite.

## Kernels

| Kernel      | Design                                                                                                                                                                              |
| ----------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Visited set | Per-thread epoch-stamped `u32` array sized to N (no clear between queries); small open-addressing set when `limit × avg_deg < N/64`.                                                |
| BFS         | Frontier vectors (current/next u32). Unbounded reachability on big graphs: direction-optimizing BFS (Beamer) using the materialized reverse CSR.                                    |
| Filters     | Opaque `graph_lite_filter` handle: edge-tag set + node-tag set, compiled to 64-bit bloom + sorted u32 codes; SIMD-friendly scan of `etag[]`. Existing single-tag entry points stay. |
| Paths       | `shortest_path` → bidirectional BFS. Yen k-shortest deferred until a tool needs alternatives.                                                                                       |

## Algorithms (C ABI, caller buffers `(id[], score[])`, explicit args — no structs)

| Entry point                    | Algorithm                                                                                                             |
| ------------------------------ | --------------------------------------------------------------------------------------------------------------------- |
| `graph_lite_pagerank`          | Pull-based over reverse CSR, f32, damping/iters/tolerance args, optional seed set ⇒ personalized PR, optional filter. |
| `graph_lite_scc`               | Iterative Tarjan (no recursion — deep graphs must not blow the stack).                                                |
| `graph_lite_wcc`               | Union-find with path halving + union by size.                                                                         |
| `graph_lite_label_propagation` | Communities; deterministic tie-break by id (reproducible output).                                                     |
| `graph_lite_k_hop_count`       | Bounded reach counts per start node (cheap "blast radius size").                                                      |

Deferred (no consumer yet): Leiden, betweenness, Yen.

## Tests

- Each algorithm vs a naive reference on random graphs (fixed seeds) + hand-built
  fixtures (cycle, star, two components, self-loops, parallel edges).
- Determinism: same input ⇒ bit-identical scores across runs and thread counts.
- Stack-depth test: 1M-node chain through SCC and DFS without stack growth.
- Bench: BFS ≥ 150M edges/s/core; PageRank 1M/5M 20 iters ≤ 300 ms single thread.

## Done when

- `algo.h` entries in the exports allowlist; C test exercises each once.
- Bench numbers recorded in `docs/graph-lite/benchmark.md` with the new baseline.
