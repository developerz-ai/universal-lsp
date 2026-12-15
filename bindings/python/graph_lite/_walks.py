"""Cursors, traversals, tag-set filters and path queries."""

import ctypes
import enum
from ctypes import byref, c_uint64

from ._abi import UINT64_MAX
from ._handle import Handle, call, expect, fill_ids
from .errors import NoPathError, Status, check


class CursorKind(enum.IntEnum):
    NODES = 0
    EDGES = 1
    OUT_EDGES = 2
    IN_EDGES = 3
    OUT_NEIGHBORS = 4
    IN_NEIGHBORS = 5


class Order(enum.IntEnum):
    BREADTH_FIRST = 0
    DEPTH_FIRST = 1


class Direction(enum.IntEnum):
    FORWARD = 0
    REVERSE = 1


class Filter(Handle):
    """A set of admitted node tags and admitted edge tags. Empty admits all."""

    def __init__(self, node_tags=(), edge_tags=()):
        out = ctypes.c_void_p()
        check(call("graph_lite_filter_create", byref(out)), "graph_lite_filter_create")
        super().__init__(out.value, destroy="graph_lite_filter_destroy")
        for tag in node_tags:
            self.add_node_tag(tag)
        for tag in edge_tags:
            self.add_edge_tag(tag)

    def add_node_tag(self, tag):
        status = call("graph_lite_filter_add_node_tag", self, tag)
        check(status, "graph_lite_filter_add_node_tag")
        return self

    def add_edge_tag(self, tag):
        status = call("graph_lite_filter_add_edge_tag", self, tag)
        check(status, "graph_lite_filter_add_edge_tag")
        return self


class _IdIterator(Handle):
    """Yields ids from a handle whose next() ends with Status.END."""

    _next_name = ""

    def __iter__(self):
        return self

    def __next__(self):
        out = c_uint64()
        status = call(self._next_name, self, byref(out))
        if status == Status.END:
            raise StopIteration
        check(status, self._next_name)
        return out.value


class Cursor(_IdIterator):
    """Ids copied at open: independent of later changes to the graph."""

    _next_name = "graph_lite_cursor_next"

    def __init__(self, graph, kind, node=0):
        from .graph import Graph  # graph.py imports this module

        expect(graph, Graph, "graph")
        out = ctypes.c_void_p()
        status = call("graph_lite_cursor_open", graph, kind, node, byref(out))
        check(status, "graph_lite_cursor_open")
        super().__init__(out.value, destroy="graph_lite_cursor_destroy")

    def drain(self):
        """Every remaining id as a list, in one call."""
        return fill_ids(
            lambda *buffer: call("graph_lite_cursor_drain", self, *buffer),
            "graph_lite_cursor_drain",
        )


class Traversal(_IdIterator):
    """Node ids of a walk computed at open. Created by :meth:`Graph.traverse`."""

    _next_name = "graph_lite_traversal_next"

    def __init__(self):
        raise TypeError("a Traversal comes from Graph.traverse(); it cannot be constructed")

    @classmethod
    def _adopt(cls, pointer):
        """Owns a pointer the library just returned to Graph.traverse."""
        traversal = cls.__new__(cls)
        Handle.__init__(traversal, pointer, destroy="graph_lite_traversal_destroy")
        return traversal

    @property
    def partial(self):
        """True when a depth or result limit cut the walk short."""
        out = ctypes.c_int()
        status = call("graph_lite_traversal_partial", self, byref(out))
        check(status, "graph_lite_traversal_partial")
        return bool(out.value)


def _limit(value):
    return UINT64_MAX if value is None else value


def _single_tags(node_tag, edge_tag):
    """The four single-tag filter arguments: flag, tag, flag, tag."""
    return (
        int(node_tag is not None),
        0 if node_tag is None else node_tag,
        int(edge_tag is not None),
        0 if edge_tag is None else edge_tag,
    )


def _refuse_both(tag_filter, node_tag, edge_tag):
    expect(tag_filter, Filter, "filter", optional=True)
    if tag_filter is not None and (node_tag is not None or edge_tag is not None):
        raise ValueError("pass either filter= or node_tag=/edge_tag=, not both")


class WalkAccess:
    """Mixin over a graph handle."""

    def cursor(self, kind, node=0):
        return Cursor(self, kind, node)

    def nodes(self):
        """Every node id, ascending."""
        return Cursor(self, CursorKind.NODES)

    def edges(self):
        """Every edge id, ascending."""
        return Cursor(self, CursorKind.EDGES)

    def traverse(
        self,
        start,
        *,
        order=Order.BREADTH_FIRST,
        direction=Direction.FORWARD,
        node_tag=None,
        edge_tag=None,
        filter=None,
        max_depth=None,
        max_results=None,
    ):
        """Walks from ``start``. Filter by one tag each, or by a :class:`Filter`."""
        _refuse_both(filter, node_tag, edge_tag)
        out = ctypes.c_void_p()
        limits = (_limit(max_depth), _limit(max_results), byref(out))
        if filter is not None:
            name = "graph_lite_traversal_open_filtered"
            status = call("graph_lite_traversal_open_filtered", self, start, order, direction, filter, *limits
            )
        else:
            name = "graph_lite_traversal_open"
            status = call("graph_lite_traversal_open", self, start, order, direction, *_single_tags(node_tag, edge_tag), *limits
            )
        check(status, name)
        return Traversal._adopt(out.value)

    def any_path(
        self, start, target, *, direction=Direction.FORWARD, node_tag=None, edge_tag=None
    ):
        """One admissible path as a list of node ids, or None when there is none."""
        tags = _single_tags(node_tag, edge_tag)
        return _path(
            lambda *buffer: call("graph_lite_any_path", self, start, target, direction, *tags, *buffer
            ),
            "graph_lite_any_path",
        )

    def shortest_path(
        self,
        start,
        target,
        *,
        direction=Direction.FORWARD,
        node_tag=None,
        edge_tag=None,
        filter=None,
    ):
        """A path with the fewest edges, or None when there is none."""
        _refuse_both(filter, node_tag, edge_tag)
        if filter is not None:
            return _path(
                lambda *buffer: call("graph_lite_shortest_path_filtered", self, start, target, direction, filter, *buffer
                ),
                "graph_lite_shortest_path_filtered",
            )
        tags = _single_tags(node_tag, edge_tag)
        return _path(
            lambda *buffer: call("graph_lite_shortest_path", self, start, target, direction, *tags, *buffer
            ),
            "graph_lite_shortest_path",
        )


def _path(call, operation):
    try:
        return fill_ids(call, operation, capacity=16)
    except NoPathError:
        return None
