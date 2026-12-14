"""Whole-graph algorithms over the subgraph a filter admits."""

import ctypes
from collections import namedtuple
from ctypes import byref, c_uint64

from ._abi import UINT32_MAX, lib
from ._handle import pointer_of
from .errors import check

#: ``labels`` maps each node id to its group's label (a node id); ``count`` is
#: the number of distinct groups.
Partition = namedtuple("Partition", ["labels", "count"])


def _id_array(values):
    values = list(values)
    return (c_uint64 * len(values))(*values) if values else None, len(values)


class AlgorithmAccess:
    """Mixin over a graph handle. Run on a snapshot to compute beside a writer."""

    def _result_buffers(self, value_type):
        capacity = self.node_count
        if capacity == 0:
            return None, None, 0
        return (c_uint64 * capacity)(), (value_type * capacity)(), capacity

    def pagerank(
        self, *, filter=None, damping=0.85, max_iterations=100, tolerance=1e-6, seeds=None
    ):
        """Scores by node id. ``seeds`` makes it personalized PageRank."""
        seed_array, seed_count = _id_array(seeds or ())
        ids, scores, capacity = self._result_buffers(ctypes.c_float)
        count = c_uint64()
        status = lib().graph_lite_pagerank(
            self._ptr, pointer_of(filter), damping, max_iterations, tolerance,
            seed_array, seed_count, ids, scores, capacity, byref(count),
        )  # fmt: skip
        check(status, "graph_lite_pagerank")
        return {ids[i]: scores[i] for i in range(count.value)}

    def _partition(self, name, filter, *leading):
        ids, labels, capacity = self._result_buffers(c_uint64)
        count, groups = c_uint64(), c_uint64()
        status = getattr(lib(), name)(
            self._ptr, pointer_of(filter), *leading, ids, labels, capacity,
            byref(count), byref(groups),
        )  # fmt: skip
        check(status, name)
        return Partition({ids[i]: labels[i] for i in range(count.value)}, groups.value)

    def strongly_connected_components(self, *, filter=None):
        """Each node's component, named by its smallest node id."""
        return self._partition("graph_lite_scc", filter)

    def weakly_connected_components(self, *, filter=None):
        """As strongly connected, with edge direction ignored."""
        return self._partition("graph_lite_wcc", filter)

    def label_propagation(self, *, filter=None, max_iterations=100):
        """Communities by label propagation."""
        return self._partition("graph_lite_label_propagation", filter, max_iterations)

    def k_hop_count(self, starts, *, max_hops=None, direction=0, filter=None):
        """For each start, how many distinct nodes are within ``max_hops`` steps.

        ``max_hops=None`` is unbounded reach. ``direction`` is a ``Direction``.
        """
        start_array, start_count = _id_array(starts)
        if start_count == 0:
            return []
        counts = (c_uint64 * start_count)()
        hops = UINT32_MAX if max_hops is None else max_hops
        status = lib().graph_lite_k_hop_count(
            self._ptr, pointer_of(filter), direction, start_array, start_count, hops, counts
        )
        check(status, "graph_lite_k_hop_count")
        return list(counts)
