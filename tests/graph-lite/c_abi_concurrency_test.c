/*
 * Compiled as C, not C++, on purpose — see c_abi_test.c. Exercises every
 * entry point of graph-lite/batch.h, graph-lite/algo.h and the filter part of
 * graph-lite/walk.h once, through the umbrella header only. Returns 0, or the
 * number of the first check that failed.
 */
#include "graph-lite.h"

int graph_lite_c_abi_concurrency_smoke(void);

static int run(graph_lite_graph* g) {
    graph_lite_graph* snap = 0;
    graph_lite_batch* batch = 0;
    graph_lite_filter* filter = 0;
    graph_lite_traversal* walk = 0;
    graph_lite_id nodes = 0, edges = 0, extra = 0, ids[4], labels[4], path[4];
    graph_lite_id start = 0;
    uint64_t count = 0, groups = 0, op = 99, reach[1];
    float scores[4];
    double debt = -1;
    int failed = 0;

    if (graph_lite_reserve_node_ids(g, 3, &nodes) != GRAPH_LITE_OK || nodes != 1)
        return 1;
    if (graph_lite_reserve_edge_ids(g, 3, &edges) != GRAPH_LITE_OK || edges != 1)
        return 2;
    if (graph_lite_batch_create(&batch) != GRAPH_LITE_OK)
        return 3;
    if (graph_lite_batch_add_node(batch, nodes, 1) != GRAPH_LITE_OK ||
        graph_lite_batch_add_node(batch, nodes + 1, 1) != GRAPH_LITE_OK ||
        graph_lite_batch_add_node(batch, nodes + 2, 2) != GRAPH_LITE_OK ||
        graph_lite_batch_add_edge(batch, edges, nodes, nodes + 1, 7) != GRAPH_LITE_OK ||
        graph_lite_batch_add_edge(batch, edges + 1, nodes + 1, nodes, 7) != GRAPH_LITE_OK ||
        graph_lite_batch_add_edge(batch, edges + 2, nodes + 1, nodes + 2, 8) != GRAPH_LITE_OK ||
        graph_lite_batch_set_int(batch, GRAPH_LITE_NODE, nodes, "i", -3) != GRAPH_LITE_OK ||
        graph_lite_batch_set_double(batch, GRAPH_LITE_NODE, nodes, "d", 0.5) != GRAPH_LITE_OK ||
        graph_lite_batch_set_bool(batch, GRAPH_LITE_EDGE, edges, "b", 1) != GRAPH_LITE_OK ||
        graph_lite_batch_set_string(batch, GRAPH_LITE_NODE, nodes + 1, "s", "x") != GRAPH_LITE_OK)
        failed = 4;
    if (!failed && graph_lite_batch_size(batch) != 10)
        failed = 5;
    if (!failed && graph_lite_batch_apply(g, batch, &op) != GRAPH_LITE_OK)
        failed = 6;
    graph_lite_batch_destroy(batch);
    batch = 0;
    if (failed)
        return failed;

    /* A refused batch names its operation and changes nothing. */
    if (graph_lite_batch_create(&batch) != GRAPH_LITE_OK)
        return 7;
    if (graph_lite_batch_remove_edge(batch, edges + 2) != GRAPH_LITE_OK ||
        graph_lite_batch_remove_node(batch, nodes + 2) != GRAPH_LITE_OK ||
        graph_lite_batch_remove_node(batch, nodes + 2) != GRAPH_LITE_OK)
        failed = 8;
    if (!failed && (graph_lite_batch_apply(g, batch, &op) != GRAPH_LITE_ERR_NOT_FOUND || op != 2 ||
                    graph_lite_node_count(g) != 3))
        failed = 9;
    graph_lite_batch_destroy(batch);
    if (failed)
        return failed;

    if (graph_lite_snapshot(g, &snap) != GRAPH_LITE_OK)
        return 10;
    if (graph_lite_add_node(snap, 1, &extra) != GRAPH_LITE_ERR_READ_ONLY)
        failed = 11;
    if (!failed && graph_lite_add_node(g, 1, &extra) != GRAPH_LITE_OK)
        failed = 12;
    if (!failed && (graph_lite_node_count(snap) != 3 || graph_lite_node_count(g) != 4))
        failed = 13;
    if (!failed && graph_lite_compact(g) != GRAPH_LITE_OK)
        failed = 14;
    if (!failed && graph_lite_compaction_debt(g, &debt) != GRAPH_LITE_OK)
        failed = 15;
    if (failed) {
        graph_lite_graph_destroy(snap);
        return failed;
    }

    if (graph_lite_filter_create(&filter) != GRAPH_LITE_OK)
        failed = 16;
    if (!failed && (graph_lite_filter_add_node_tag(filter, 1) != GRAPH_LITE_OK ||
                    graph_lite_filter_add_edge_tag(filter, 7) != GRAPH_LITE_OK))
        failed = 17;
    if (!failed && graph_lite_traversal_open_filtered(snap, nodes, GRAPH_LITE_WALK_BREADTH_FIRST,
                                                      GRAPH_LITE_WALK_FORWARD, filter, UINT64_MAX,
                                                      UINT64_MAX, &walk) != GRAPH_LITE_OK)
        failed = 18;
    graph_lite_traversal_destroy(walk);
    if (!failed &&
        (graph_lite_shortest_path_filtered(snap, nodes, nodes + 1, GRAPH_LITE_WALK_FORWARD, filter,
                                           path, 4, &count) != GRAPH_LITE_OK ||
         count != 2))
        failed = 19;
    if (!failed && (graph_lite_pagerank(snap, filter, 0.85, 20, 0.0, 0, 0, ids, scores, 4,
                                        &count) != GRAPH_LITE_OK ||
                    count != 2))
        failed = 20;
    if (!failed && (graph_lite_scc(snap, 0, ids, labels, 4, &count, &groups) != GRAPH_LITE_OK ||
                    groups != 2 || labels[1] != nodes))
        failed = 21;
    if (!failed &&
        (graph_lite_wcc(snap, 0, 0, 0, 0, &count, &groups) != GRAPH_LITE_ERR_BUFFER_TOO_SMALL ||
         count != 3))
        failed = 22;
    if (!failed && (graph_lite_label_propagation(snap, 0, 5, ids, labels, 4, &count, &groups) !=
                        GRAPH_LITE_OK ||
                    count != 3))
        failed = 23;
    start = nodes;
    if (!failed && (graph_lite_k_hop_count(snap, 0, GRAPH_LITE_WALK_FORWARD, &start, 1, 2, reach) !=
                        GRAPH_LITE_OK ||
                    reach[0] != 2))
        failed = 24;
    graph_lite_filter_destroy(filter);
    graph_lite_graph_destroy(snap);
    return failed;
}

int graph_lite_c_abi_concurrency_smoke(void) {
    graph_lite_graph* g = 0;
    int result;
    if (graph_lite_graph_create(&g) != GRAPH_LITE_OK)
        return 100;
    result = run(g);
    graph_lite_graph_destroy(g);
    return result;
}
