"""Typed key/value properties on nodes and edges."""

import ctypes
import enum
from ctypes import byref

from ._handle import call
from .errors import Status, check


class ValueKind(enum.IntEnum):
    INT = 0
    DOUBLE = 1
    BOOL = 2
    STRING = 3


SETTERS = {
    bool: "graph_lite_set_bool",
    int: "graph_lite_set_int",
    float: "graph_lite_set_double",
    str: "graph_lite_set_string",
}


def setter_for(value, setters):
    """The entry point in ``setters`` that stores ``value``, and the value to pass."""
    for kind in (bool, int, float, str):  # bool first: it is an int too
        if isinstance(value, kind):
            return setters[kind], int(value) if kind is bool else value
    raise TypeError(
        f"a property value is a bool, int, float or str; got {type(value).__name__} ({value!r})"
    )


class PropertyAccess:
    """Mixin over a graph handle. ``kind`` is ``Kind.NODE`` or ``Kind.EDGE``."""

    def set_property(self, kind, owner, key, value):
        """Stores ``value`` under ``key``; the Python type picks the value kind."""
        name, converted = setter_for(value, SETTERS)
        check(call(name, self, kind, owner, key, converted), name)

    def property_kind(self, kind, owner, key):
        out = ctypes.c_int()
        status = call("graph_lite_property_kind", self, kind, owner, key, byref(out))
        check(status, "graph_lite_property_kind")
        return ValueKind(out.value)

    def get_property(self, kind, owner, key):
        """Reads a property as bool, int, float or str. Missing -> NotFoundError."""
        value_kind = self.property_kind(kind, owner, key)
        if value_kind is ValueKind.STRING:
            return self._get_string(kind, owner, key)
        arguments = (self, kind, owner, key)
        if value_kind is ValueKind.INT:
            out = ctypes.c_int64()
            check(call("graph_lite_get_int", *arguments, byref(out)), "graph_lite_get_int")
            return out.value
        if value_kind is ValueKind.DOUBLE:
            out = ctypes.c_double()
            check(call("graph_lite_get_double", *arguments, byref(out)), "graph_lite_get_double")
            return out.value
        out = ctypes.c_int()
        check(call("graph_lite_get_bool", *arguments, byref(out)), "graph_lite_get_bool")
        return bool(out.value)

    def _get_string(self, kind, owner, key):
        length = ctypes.c_size_t()
        status = call("graph_lite_get_string", self, kind, owner, key, None, 0, byref(length))
        if status != Status.BUFFER_TOO_SMALL:
            check(status, "graph_lite_get_string")
        buffer = ctypes.create_string_buffer(length.value + 1)
        status = call("graph_lite_get_string", self, kind, owner, key, buffer, len(buffer), byref(length)
        )
        check(status, "graph_lite_get_string")
        return buffer.raw[: length.value].decode("utf-8")

    def remove_property(self, kind, owner, key):
        status = call("graph_lite_remove_property", self, kind, owner, key)
        check(status, "graph_lite_remove_property")
