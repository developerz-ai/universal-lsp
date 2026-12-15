"""An ordered list of writes recorded off-graph and applied all or nothing."""

import ctypes
from ctypes import byref

from ._handle import Handle, call
from ._properties import setter_for
from .errors import check

SETTERS = {
    bool: "graph_lite_batch_set_bool",
    int: "graph_lite_batch_set_int",
    float: "graph_lite_batch_set_double",
    str: "graph_lite_batch_set_string",
}


class Batch(Handle):
    """Build on any one thread, then :meth:`Graph.apply`. Reusable after apply.

    Added ids must come from ``Graph.reserve_node_ids`` / ``reserve_edge_ids``
    on the graph the batch is applied to.
    """

    def __init__(self):
        out = ctypes.c_void_p()
        check(call("graph_lite_batch_create", byref(out)), "graph_lite_batch_create")
        super().__init__(out.value, destroy="graph_lite_batch_destroy")

    def __len__(self):
        return call("graph_lite_batch_size", self)

    def add_node(self, node, tag):
        status = call("graph_lite_batch_add_node", self, node, tag)
        check(status, "graph_lite_batch_add_node")
        return self

    def add_edge(self, edge, source, target, tag):
        status = call("graph_lite_batch_add_edge", self, edge, source, target, tag)
        check(status, "graph_lite_batch_add_edge")
        return self

    def remove_node(self, node):
        status = call("graph_lite_batch_remove_node", self, node)
        check(status, "graph_lite_batch_remove_node")
        return self

    def remove_edge(self, edge):
        status = call("graph_lite_batch_remove_edge", self, edge)
        check(status, "graph_lite_batch_remove_edge")
        return self

    def set_property(self, kind, owner, key, value):
        """Records a property write; the Python type picks the value kind."""
        name, converted = setter_for(value, SETTERS)
        check(call(name, self, kind, owner, key, converted), name)
        return self
