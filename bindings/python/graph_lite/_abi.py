"""The graph-lite C ABI as ctypes sees it: one table, bound eagerly at load.

``SIGNATURES`` is checked against graph-lite.h by
tests/graph-lite/bindings/abi_coverage.test.ts -- every exported entry point must
be here with the same parameter widths, and nothing stale may remain.
"""

import ctypes
import os
import sys
import threading

from .errors import LibraryLoadError

LIBRARY_ENV = "GRAPH_LITE_LIBRARY"
UINT32_MAX = 2**32 - 1
UINT64_MAX = 2**64 - 1


def _checked(base, low, high):
    """A ctypes integer that refuses a value it would otherwise silently wrap."""

    class Checked(base):
        @classmethod
        def from_param(cls, value):
            if isinstance(value, bool) or not isinstance(value, int):
                raise TypeError(f"expected an int, got {type(value).__name__} ({value!r})")
            if not low <= value <= high:
                raise OverflowError(f"{value} is outside [{low}, {high}]")
            return base(value)

    Checked.__name__ = base.__name__
    return Checked


class _Text(ctypes.c_char_p):
    """A NUL-terminated string argument. A str is sent as UTF-8."""

    @classmethod
    def from_param(cls, value):
        if isinstance(value, str):
            value = value.encode("utf-8")
        if not isinstance(value, bytes):
            raise TypeError(f"expected str or bytes, got {type(value).__name__}")
        if b"\0" in value:
            raise ValueError(f"{value!r} contains a NUL byte; the C ABI would truncate it there")
        return ctypes.c_char_p(value)


VOID = None
PTR = ctypes.c_void_p
STR = _Text
I32 = _checked(ctypes.c_int, -(2**31), 2**31 - 1)
U16 = ctypes.c_uint16
U32 = _checked(ctypes.c_uint32, 0, UINT32_MAX)
U64 = _checked(ctypes.c_uint64, 0, UINT64_MAX)
I64 = _checked(ctypes.c_int64, -(2**63), 2**63 - 1)
F64 = ctypes.c_double
USIZE = _checked(ctypes.c_size_t, 0, ctypes.c_size_t(-1).value)

# Return types are plain ctypes: a checked subclass would come back unconverted.
_RETURNS = {
    VOID: None,
    STR: ctypes.c_char_p,
    I32: ctypes.c_int,
    U16: ctypes.c_uint16,
    U64: ctypes.c_uint64,
    USIZE: ctypes.c_size_t,
}

SIGNATURES = {
    "graph_lite_pagerank": (I32, [PTR, PTR, F64, U32, F64, PTR, U64, PTR, PTR, U64, PTR]),
    "graph_lite_scc": (I32, [PTR, PTR, PTR, PTR, U64, PTR, PTR]),
    "graph_lite_wcc": (I32, [PTR, PTR, PTR, PTR, U64, PTR, PTR]),
    "graph_lite_label_propagation": (I32, [PTR, PTR, U32, PTR, PTR, U64, PTR, PTR]),
    "graph_lite_k_hop_count": (I32, [PTR, PTR, I32, PTR, U64, U32, PTR]),
    "graph_lite_snapshot": (I32, [PTR, PTR]),
    "graph_lite_reserve_node_ids": (I32, [PTR, U64, PTR]),
    "graph_lite_reserve_edge_ids": (I32, [PTR, U64, PTR]),
    "graph_lite_batch_create": (I32, [PTR]),
    "graph_lite_batch_destroy": (VOID, [PTR]),
    "graph_lite_batch_size": (U64, [PTR]),
    "graph_lite_batch_add_node": (I32, [PTR, U64, U64]),
    "graph_lite_batch_add_edge": (I32, [PTR, U64, U64, U64, U64]),
    "graph_lite_batch_remove_node": (I32, [PTR, U64]),
    "graph_lite_batch_remove_edge": (I32, [PTR, U64]),
    "graph_lite_batch_set_int": (I32, [PTR, I32, U64, STR, I64]),
    "graph_lite_batch_set_double": (I32, [PTR, I32, U64, STR, F64]),
    "graph_lite_batch_set_bool": (I32, [PTR, I32, U64, STR, I32]),
    "graph_lite_batch_set_string": (I32, [PTR, I32, U64, STR, STR]),
    "graph_lite_batch_apply": (I32, [PTR, PTR, PTR]),
    "graph_lite_compaction_debt": (I32, [PTR, PTR]),
    "graph_lite_compact": (I32, [PTR]),
    "graph_lite_version": (VOID, [PTR, PTR, PTR]),
    "graph_lite_check_version": (I32, [I32, I32, I32]),
    "graph_lite_version_string": (STR, []),
    "graph_lite_status_string": (STR, [I32]),
    "graph_lite_graph_create": (I32, [PTR]),
    "graph_lite_graph_destroy": (VOID, [PTR]),
    "graph_lite_add_node": (I32, [PTR, U64, PTR]),
    "graph_lite_remove_node": (I32, [PTR, U64]),
    "graph_lite_node_tag": (I32, [PTR, U64, PTR]),
    "graph_lite_add_edge": (I32, [PTR, U64, U64, U64, PTR]),
    "graph_lite_remove_edge": (I32, [PTR, U64]),
    "graph_lite_edge_info": (I32, [PTR, U64, PTR, PTR, PTR]),
    "graph_lite_node_count": (USIZE, [PTR]),
    "graph_lite_edge_count": (USIZE, [PTR]),
    "graph_lite_out_edges": (I32, [PTR, U64, PTR, USIZE, PTR]),
    "graph_lite_in_edges": (I32, [PTR, U64, PTR, USIZE, PTR]),
    "graph_lite_node_out_degree": (I32, [PTR, U64, PTR]),
    "graph_lite_node_in_degree": (I32, [PTR, U64, PTR]),
    "graph_lite_node_out_neighbors": (I32, [PTR, U64, PTR, U64, PTR]),
    "graph_lite_node_in_neighbors": (I32, [PTR, U64, PTR, U64, PTR]),
    "graph_lite_graph_memory_usage": (I32, [PTR, PTR]),
    "graph_lite_format_version": (U16, []),
    "graph_lite_save": (I32, [PTR, STR, PTR]),
    "graph_lite_load": (I32, [STR, PTR, PTR]),
    "graph_lite_set_int": (I32, [PTR, I32, U64, STR, I64]),
    "graph_lite_set_double": (I32, [PTR, I32, U64, STR, F64]),
    "graph_lite_set_bool": (I32, [PTR, I32, U64, STR, I32]),
    "graph_lite_set_string": (I32, [PTR, I32, U64, STR, STR]),
    "graph_lite_property_kind": (I32, [PTR, I32, U64, STR, PTR]),
    "graph_lite_get_int": (I32, [PTR, I32, U64, STR, PTR]),
    "graph_lite_get_double": (I32, [PTR, I32, U64, STR, PTR]),
    "graph_lite_get_bool": (I32, [PTR, I32, U64, STR, PTR]),
    "graph_lite_get_string": (I32, [PTR, I32, U64, STR, PTR, USIZE, PTR]),
    "graph_lite_remove_property": (I32, [PTR, I32, U64, STR]),
    "graph_lite_cursor_open": (I32, [PTR, I32, U64, PTR]),
    "graph_lite_cursor_next": (I32, [PTR, PTR]),
    "graph_lite_cursor_drain": (I32, [PTR, PTR, U64, PTR]),
    "graph_lite_cursor_destroy": (VOID, [PTR]),
    "graph_lite_traversal_open": (I32, [PTR, U64, I32, I32, I32, U64, I32, U64, U64, U64, PTR]),
    "graph_lite_traversal_next": (I32, [PTR, PTR]),
    "graph_lite_traversal_partial": (I32, [PTR, PTR]),
    "graph_lite_traversal_destroy": (VOID, [PTR]),
    "graph_lite_any_path": (I32, [PTR, U64, U64, I32, I32, U64, I32, U64, PTR, U64, PTR]),
    "graph_lite_shortest_path": (I32, [PTR, U64, U64, I32, I32, U64, I32, U64, PTR, U64, PTR]),
    "graph_lite_filter_create": (I32, [PTR]),
    "graph_lite_filter_destroy": (VOID, [PTR]),
    "graph_lite_filter_add_node_tag": (I32, [PTR, U64]),
    "graph_lite_filter_add_edge_tag": (I32, [PTR, U64]),
    "graph_lite_traversal_open_filtered": (I32, [PTR, U64, I32, I32, PTR, U64, U64, PTR]),
    "graph_lite_shortest_path_filtered": (I32, [PTR, U64, U64, I32, PTR, PTR, U64, PTR]),
}

_library = None
_library_path = None
_load_lock = threading.Lock()


def _reset_load_lock_in_child():
    # A fork taken while another thread held the lock would leave the child
    # with a lock nobody can release; the child has only the forking thread.
    global _load_lock
    _load_lock = threading.Lock()


if hasattr(os, "register_at_fork"):
    os.register_at_fork(after_in_child=_reset_load_lock_in_child)


def _default_name():
    if sys.platform == "darwin":
        return "libgraph-lite.dylib"
    if sys.platform == "win32":
        return "graph-lite.dll"
    return "libgraph-lite.so"


def _target(path):
    """What to hand the loader. An EXPLICIT path -- the argument or the
    environment variable -- is canonicalized, so two spellings of one file
    compare equal. The fallback name is passed through untouched: resolving it
    here would find a same-named file in the working directory, which the
    platform loader's search deliberately does not.
    """
    explicit = path or os.environ.get(LIBRARY_ENV)
    if not explicit:
        return _default_name()
    explicit = os.fspath(explicit)
    return os.path.realpath(explicit) if os.path.exists(explicit) else explicit


def load_library(path=None):
    """Loads the shared library and binds every entry point, once per process.

    ``path`` wins, then ``$GRAPH_LITE_LIBRARY``, then the platform loader's own
    search for the library's default name. Called implicitly on first use.
    Naming the bound library again is a no-op; naming another one raises, because
    live handles belong to the library that made them.
    """
    global _library, _library_path
    target = _target(path)
    # One thread checks, binds and publishes at a time: two first loads of
    # different builds must not both pass the check.
    with _load_lock:
        if _library is not None:
            if target == _library_path:
                return _library
            raise LibraryLoadError(
                f"graph-lite is already bound to '{_library_path}' in this process; cannot "
                f"load '{target}' as well. Choose the library before the first graph-lite call."
            )
        handle = _bind(target)
        _library, _library_path = handle, target
        return handle


def _bind(target):
    try:
        handle = ctypes.CDLL(target)
    except OSError as error:
        raise LibraryLoadError(
            f"cannot load the graph-lite shared library '{target}': {error}. "
            f"Set {LIBRARY_ENV} to its full path or call graph_lite.load_library(path)."
        ) from error
    for name, (returns, arguments) in SIGNATURES.items():
        try:
            function = getattr(handle, name)
        except AttributeError as error:
            raise LibraryLoadError(
                f"'{target}' does not export {name}: it is older than this binding. "
                "Load a graph-lite build that matches."
            ) from error
        function.restype = _RETURNS[returns]
        function.argtypes = arguments
    return handle


def lib():
    return _library if _library is not None else load_library()
