"""Whole-graph algorithms over the subgraph a filter admits."""

import ctypes
from collections import namedtuple
from ctypes import byref, c_uint64

from ._abi import UINT32_MAX, U64
from ._handle import call
from .errors import Status, check

#: ``labels`` maps each node id to its group's label (a node id); ``count`` is
#: the number of distinct groups.
Partition = namedtuple("Partition", ["labels", "count"])


def _id_array(values):
    """An input id array, each element range-checked: ctypes would truncate it."""
    values = [U64.from_param(value) for value in values]
    return (c_uint64 * len(values))(*values) if values else None, len(values)


def _sized(operation, value_type, run):
    """Runs a per-node algorithm into buffers sized for the admitted nodes only.

    ``run(ids, values, capacity, count_ref)`` is one ABI call. The first, with
    NULL buffers and capacity 0, is the ABI's size query: it computes nothing.
    Returns the ids and their values as two lists.
    """
    count = c_uint64()
    status = run(None, None, 0, byref(count))
    if status != Status.BUFFER_TOO_SMALL:
        check(status, operation)
        return [], []
    capacity = count.value
    ids, values = (c_uint64 * capacity)(), (value_type * capacity)()
    check(run(ids, values, capacity, byref(count)), operation)
    return ids[: count.value], values[: count.value]


class AlgorithmAccess:
    """Mixin over a graph handle. Run on a snapshot to compute beside a writer."""

    def pagerank(
        self, *, filter=None, damping=0.85, max_iterations=100, tolerance=1e-6, seeds=None
    ):
        """Scores by node id. ``seeds`` makes it personalized PageRank."""
        seed_array, seed_count = _id_array(seeds or ())
        ids, scores = _sized(
            "graph_lite_pagerank",
            ctypes.c_float,
            lambda *buffers: call(
                "graph_lite_pagerank", self, filter, damping, max_iterations, tolerance,
                seed_array, seed_count, *buffers,
            ),  # fmt: skip
        )
        return dict(zip(ids, scores))

    def _partition(self, name, filter, *leading):
        groups = c_uint64()
        ids, labels = _sized(
            name,
            c_uint64,
            lambda *buffers: call(name, self, filter, *leading, *buffers, byref(groups)),
        )
        return Partition(dict(zip(ids, labels)), groups.value)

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
        status = call("graph_lite_k_hop_count", self, filter, direction, start_array, start_count, hops, counts
        )
        check(status, "graph_lite_k_hop_count")
        return list(counts)
