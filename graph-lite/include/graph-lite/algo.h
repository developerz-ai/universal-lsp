/*
 * graph-lite/algo.h — whole-graph algorithms: PageRank, strongly and weakly
 * connected components, label-propagation communities, k-hop reach counts.
 *
 * Part of the graph-lite C ABI. Embedders include graph-lite.h, never this
 * file directly: the umbrella is the single supported include
 * (docs/architecture/decisions/0008-graph-lite-thread-contract-snapshot-batch.md).
 *
 * COMMON CONTRACT (docs/graph-lite/algorithms.md)
 *   - The input is the subgraph a filter admits (graph-lite/walk.h; NULL
 *     admits everything): the live nodes whose tag passes, and the edges
 *     whose tag passes between two such nodes.
 *   - Per-node results go to caller buffers indexed alike: ids[i] is a node,
 *     ascending, and the result array's [i] is that node's value. *out_count
 *     is always set to the number of admitted nodes. capacity below it ->
 *     BUFFER_TOO_SMALL with nothing computed or written; capacity 0 with NULL
 *     buffers is the size query. A NULL buffer with capacity > 0 -> invalid.
 *   - Results are deterministic: the same graph state gives bit-identical
 *     output on every run and every thread.
 *   - Reads only, any handle: run them on a snapshot to compute beside a
 *     writer. Allocation failure -> OUT_OF_MEMORY.
 */
#ifndef GRAPH_LITE_ALGO_H
#define GRAPH_LITE_ALGO_H

#include "core.h"
#include "walk.h"

#ifdef __cplusplus
extern "C" {
#endif

/* PageRank by power iteration, pulling along incoming edges. Each node starts
 * at the teleport distribution; each round a node keeps (1 - damping) of the
 * teleport mass plus damping times what its in-neighbours send (their score
 * divided by their admitted out-degree, once per parallel edge). Mass from
 * nodes with no admitted out-edge is spread by the teleport distribution, so
 * scores sum to 1.
 *
 * seeds NULL with seed_count 0: uniform teleport (classic PageRank). Otherwise
 * personalized PageRank: teleport is uniform over the seeds, each of which
 * must be an admitted node (else NOT_FOUND); duplicates count once.
 * damping in [0, 1), tolerance >= 0 -> else INVALID_ARGUMENT. Stops after
 * max_iterations rounds or when the L1 change of a round is <= tolerance. */
GRAPH_LITE_API
graph_lite_status graph_lite_pagerank(const graph_lite_graph* graph,
                                      const graph_lite_filter* filter, double damping,
                                      uint32_t max_iterations, double tolerance,
                                      const graph_lite_id* seeds, uint64_t seed_count,
                                      graph_lite_id* ids, float* scores, uint64_t capacity,
                                      uint64_t* out_count);

/* Strongly connected components (iterative Tarjan; depth is bounded by the
 * heap, not the stack). components[i] names the component of ids[i] by its
 * smallest node id. *out_components (optional) receives the component count. */
GRAPH_LITE_API
graph_lite_status graph_lite_scc(const graph_lite_graph* graph, const graph_lite_filter* filter,
                                 graph_lite_id* ids, graph_lite_id* components, uint64_t capacity,
                                 uint64_t* out_count, uint64_t* out_components);

/* Weakly connected components (edge direction ignored; union-find). Labels
 * and the optional count as graph_lite_scc. */
GRAPH_LITE_API
graph_lite_status graph_lite_wcc(const graph_lite_graph* graph, const graph_lite_filter* filter,
                                 graph_lite_id* ids, graph_lite_id* components, uint64_t capacity,
                                 uint64_t* out_count, uint64_t* out_components);

/* Communities by label propagation over edges taken in both directions. Every
 * node starts labelled with its own id; rounds visit nodes in ascending id
 * order and give each the label most frequent among its neighbours (one vote
 * per edge), ties to the smallest label; a node without neighbours keeps its
 * own. Stops after a round with no change or after max_iterations rounds.
 * labels[i] is a node id; *out_communities (optional) the distinct count. */
GRAPH_LITE_API
graph_lite_status graph_lite_label_propagation(const graph_lite_graph* graph,
                                               const graph_lite_filter* filter,
                                               uint32_t max_iterations, graph_lite_id* ids,
                                               graph_lite_id* labels, uint64_t capacity,
                                               uint64_t* out_count, uint64_t* out_communities);

/* For each of start_count starts, the number of distinct admitted nodes
 * reachable in 1..max_hops steps along `direction`, the start itself
 * excluded; UINT32_MAX hops means unbounded reach. counts has start_count
 * entries. A start that is not a live node -> NOT_FOUND; a start the filter
 * would reject still counts its reach (walks admit their start). */
GRAPH_LITE_API
graph_lite_status graph_lite_k_hop_count(const graph_lite_graph* graph,
                                         const graph_lite_filter* filter,
                                         graph_lite_walk_direction direction,
                                         const graph_lite_id* starts, uint64_t start_count,
                                         uint32_t max_hops, uint64_t* counts);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* GRAPH_LITE_ALGO_H */
