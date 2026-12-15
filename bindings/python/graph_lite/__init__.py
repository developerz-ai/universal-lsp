"""graph-lite for Python: a thin, complete wrapper over the C ABI.

The shared library is loaded with ctypes on first use -- from
``$GRAPH_LITE_LIBRARY`` when set, else by the platform loader -- or explicitly
with :func:`load_library`.
"""

import ctypes
from ctypes import byref

from ._abi import LIBRARY_ENV, lib, load_library
from ._properties import ValueKind
from ._walks import Cursor, CursorKind, Direction, Filter, Order, Traversal
from .algo import Partition
from .batch import Batch
from .errors import (
    BufferTooSmallError,
    ClosedError,
    CorruptError,
    GraphLiteError,
    InvalidArgumentError,
    IoError,
    LibraryLoadError,
    NoPathError,
    NotFoundError,
    OutOfMemoryError,
    ReadOnlyError,
    Status,
    UnsupportedError,
    VersionMismatchError,
    check,
)
from .graph import Graph, Kind


def version():
    """``(major, minor, patch)`` of the loaded library."""
    major, minor, patch = ctypes.c_int(), ctypes.c_int(), ctypes.c_int()
    lib().graph_lite_version(byref(major), byref(minor), byref(patch))
    return major.value, minor.value, patch.value


def version_string():
    return lib().graph_lite_version_string().decode("ascii")


def check_version(major, minor, patch):
    """Raises VersionMismatchError unless the loaded library is exactly this version."""
    check(lib().graph_lite_check_version(major, minor, patch), "graph_lite_check_version")


def format_version():
    """The on-disk format version the loaded library writes and accepts."""
    return lib().graph_lite_format_version()


def status_string(status):
    """Human-readable text for a status code; never fails, even for an unknown one."""
    return lib().graph_lite_status_string(int(status)).decode("utf-8", "replace")


__all__ = [
    "LIBRARY_ENV",
    "Batch",
    "BufferTooSmallError",
    "ClosedError",
    "CorruptError",
    "Cursor",
    "CursorKind",
    "Direction",
    "Filter",
    "Graph",
    "GraphLiteError",
    "InvalidArgumentError",
    "IoError",
    "Kind",
    "LibraryLoadError",
    "NoPathError",
    "NotFoundError",
    "OutOfMemoryError",
    "Partition",
    "ReadOnlyError",
    "Status",
    "Traversal",
    "UnsupportedError",
    "ValueKind",
    "VersionMismatchError",
    "check_version",
    "format_version",
    "load_library",
    "status_string",
    "version",
    "version_string",
]
