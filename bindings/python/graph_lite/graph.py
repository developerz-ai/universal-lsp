"""The graph handle: nodes, edges, store queries, snapshots and files."""

import ctypes
import enum
import os
from ctypes import byref, c_size_t, c_uint64

from ._handle import Handle, call, expect, fill_ids
from ._properties import PropertyAccess
from ._walks import WalkAccess
from .algo import AlgorithmAccess
from .batch import Batch
from .errors import check


class Kind(enum.IntEnum):
    """Which id space a property owner belongs to."""

    NODE = 0
    EDGE = 1


class Graph(PropertyAccess, WalkAccess, AlgorithmAccess, Handle):
    """A property graph. One writer; share a :meth:`snapshot` between threads."""

    def __init__(self):
        out = ctypes.c_void_p()
        check(call("graph_lite_graph_create", byref(out)), "graph_lite_graph_create")
        super().__init__(out.value, destroy="graph_lite_graph_destroy")

    @classmethod
    def _adopt(cls, pointer):
        graph = cls.__new__(cls)
        Handle.__init__(graph, pointer, destroy="graph_lite_graph_destroy")
        return graph

    # -- files ---------------------------------------------------------------

    @classmethod
    def load(cls, path):
        """Opens a saved file as a new graph. Errors carry ``offset``."""
        out = ctypes.c_void_p()
        offset = c_uint64()
        status = call("graph_lite_load", os.fsencode(path), byref(out), byref(offset))
        check(status, "graph_lite_load", offset=offset.value)
        return cls._adopt(out.value)

    def save(self, path):
        """Writes the graph to ``path`` atomically; returns the file size in bytes."""
        offset = c_uint64()
        status = call("graph_lite_save", self, os.fsencode(path), byref(offset))
        check(status, "graph_lite_save", offset=offset.value)
        return offset.value

    # -- nodes and edges -----------------------------------------------------

    def add_node(self, tag):
        out = c_uint64()
        check(call("graph_lite_add_node", self, tag, byref(out)), "graph_lite_add_node")
        return out.value

    def remove_node(self, node):
        """Removes a node, its incident edges and their properties."""
        check(call("graph_lite_remove_node", self, node), "graph_lite_remove_node")

    def node_tag(self, node):
        out = c_uint64()
        check(call("graph_lite_node_tag", self, node, byref(out)), "graph_lite_node_tag")
        return out.value

    def add_edge(self, source, target, tag):
        out = c_uint64()
        status = call("graph_lite_add_edge", self, source, target, tag, byref(out))
        check(status, "graph_lite_add_edge")
        return out.value

    def remove_edge(self, edge):
        check(call("graph_lite_remove_edge", self, edge), "graph_lite_remove_edge")

    def edge_info(self, edge):
        """Returns ``(source, target, tag)``."""
        source, target, tag = c_uint64(), c_uint64(), c_uint64()
        status = call("graph_lite_edge_info", self, edge, byref(source), byref(target), byref(tag)
        )
        check(status, "graph_lite_edge_info")
        return source.value, target.value, tag.value

    @property
    def node_count(self):
        return call("graph_lite_node_count", self)

    @property
    def edge_count(self):
        return call("graph_lite_edge_count", self)

    # -- store queries -------------------------------------------------------

    def out_edges(self, node):
        """Ids of the edges leaving ``node``, ascending."""
        return fill_ids(
            lambda *buffer: call("graph_lite_out_edges", self, node, *buffer),
            "graph_lite_out_edges",
            count_type=c_size_t,
        )

    def in_edges(self, node):
        """Ids of the edges entering ``node``, ascending."""
        return fill_ids(
            lambda *buffer: call("graph_lite_in_edges", self, node, *buffer),
            "graph_lite_in_edges",
            count_type=c_size_t,
        )

    def out_degree(self, node):
        out = c_uint64()
        status = call("graph_lite_node_out_degree", self, node, byref(out))
        check(status, "graph_lite_node_out_degree")
        return out.value

    def in_degree(self, node):
        out = c_uint64()
        status = call("graph_lite_node_in_degree", self, node, byref(out))
        check(status, "graph_lite_node_in_degree")
        return out.value

    def out_neighbors(self, node):
        """Neighbor node ids along outgoing edges, in unspecified order."""
        return fill_ids(
            lambda *buffer: call("graph_lite_node_out_neighbors", self, node, *buffer),
            "graph_lite_node_out_neighbors",
        )

    def in_neighbors(self, node):
        """Neighbor node ids along incoming edges, in unspecified order."""
        return fill_ids(
            lambda *buffer: call("graph_lite_node_in_neighbors", self, node, *buffer),
            "graph_lite_node_in_neighbors",
        )

    def memory_usage(self):
        """Footprint estimate in bytes."""
        out = c_uint64()
        status = call("graph_lite_graph_memory_usage", self, byref(out))
        check(status, "graph_lite_graph_memory_usage")
        return out.value

    # -- snapshots, reservations, batches, compaction ------------------------

    def snapshot(self):
        """A read-only graph frozen now. It may outlive this graph; close it too."""
        out = ctypes.c_void_p()
        check(call("graph_lite_snapshot", self, byref(out)), "graph_lite_snapshot")
        return type(self)._adopt(out.value)

    def reserve_node_ids(self, count):
        """Reserves ``count`` consecutive node ids for a batch; returns a range."""
        out = c_uint64()
        status = call("graph_lite_reserve_node_ids", self, count, byref(out))
        check(status, "graph_lite_reserve_node_ids")
        return range(out.value, out.value + count)

    def reserve_edge_ids(self, count):
        """Reserves ``count`` consecutive edge ids for a batch; returns a range."""
        out = c_uint64()
        status = call("graph_lite_reserve_edge_ids", self, count, byref(out))
        check(status, "graph_lite_reserve_edge_ids")
        return range(out.value, out.value + count)

    def apply(self, batch):
        """Applies a batch, all or nothing. A refusal carries ``batch_index``."""
        expect(batch, Batch, "batch")
        untouched = 2**64 - 1
        index = c_uint64(untouched)
        status = call("graph_lite_batch_apply", self, batch, byref(index))
        refused = None if index.value == untouched else index.value
        check(status, "graph_lite_batch_apply", batch_index=refused)

    def compaction_debt(self):
        out = ctypes.c_double()
        status = call("graph_lite_compaction_debt", self, byref(out))
        check(status, "graph_lite_compaction_debt")
        return out.value

    def compact(self):
        """Builds a compacted base on the calling thread; the next write installs it."""
        check(call("graph_lite_compact", self), "graph_lite_compact")
