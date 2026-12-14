"""Ownership of one opaque C handle: released exactly once, never leaked."""

import ctypes
import weakref

from .errors import ClosedError, Status, check


class Handle:
    """Closes on ``close()``, on leaving a ``with`` block, or at collection."""

    def __init__(self, pointer, destroy):
        self._pointer = pointer
        self._finalizer = weakref.finalize(self, destroy, pointer)

    @property
    def closed(self):
        return not self._finalizer.alive

    def close(self):
        """Releases the handle. Safe to call more than once."""
        self._finalizer()

    @property
    def _ptr(self):
        if self.closed:
            raise ClosedError(f"{type(self).__name__} is closed")
        return self._pointer

    def __enter__(self):
        return self

    def __exit__(self, *_exc):
        self.close()


def pointer_of(handle):
    """The raw pointer of an optional handle; None stays NULL."""
    return None if handle is None else handle._ptr


def fill_ids(call, operation, *, capacity=0, count_type=ctypes.c_uint64):
    """Runs a caller-buffer listing, growing the buffer to the size it asks for.

    ``call(buffer, capacity, count_ref)`` is one ABI call; a NULL buffer with
    capacity 0 is the size query.
    """
    while True:
        buffer = (ctypes.c_uint64 * capacity)() if capacity else None
        count = count_type()
        status = call(buffer, capacity, ctypes.byref(count))
        if status == Status.BUFFER_TOO_SMALL and count.value > capacity:
            capacity = count.value
            continue
        check(status, operation)
        return buffer[: count.value] if buffer is not None else []

