"""Ownership of one opaque C handle: released exactly once, never leaked."""

import ctypes
import threading
import weakref

from ._abi import lib
from .errors import ClosedError, Status, check


class _Lease:
    """One native handle's lifetime, apart from its wrapper so a finalizer can hold it.

    ctypes releases the GIL during a call, so another thread can close a handle
    that is in use. The native release therefore waits for the calls in flight:
    it runs at close when there are none, else when the last one returns.
    """

    def __init__(self, pointer, destroy):
        self.pointer = pointer
        self.closed = False
        self._destroy = destroy
        self._lock = threading.Lock()
        self._in_flight = 0

    def borrow(self, owner):
        with self._lock:
            if self.closed:
                raise ClosedError(f"{owner} is closed")
            self._in_flight += 1
        return self.pointer

    def give_back(self):
        with self._lock:
            self._in_flight -= 1
            release = self.closed and self._in_flight == 0
        if release:
            self._release()

    def close(self):
        with self._lock:
            if self.closed:
                return
            self.closed = True
            release = self._in_flight == 0
        if release:
            self._release()

    def _release(self):
        getattr(lib(), self._destroy)(self.pointer)


class Handle:
    """Closes on ``close()``, on leaving a ``with`` block, or at collection.

    ``destroy`` names the entry point that releases ``pointer``.
    """

    def __init__(self, pointer, destroy):
        self._lease = _Lease(pointer, destroy)
        weakref.finalize(self, self._lease.close)

    @property
    def closed(self):
        return self._lease.closed

    def close(self):
        """Releases the handle once no call is using it. Safe to call more than once."""
        self._lease.close()

    def __enter__(self):
        return self

    def __exit__(self, *_exc):
        self.close()


def call(name, *arguments):
    """Calls one entry point. A Handle argument is passed as its pointer and
    kept alive until the call returns; a closed one raises ClosedError."""
    borrowed = []
    try:
        converted = []
        for argument in arguments:
            if isinstance(argument, Handle):
                converted.append(argument._lease.borrow(type(argument).__name__))
                borrowed.append(argument._lease)
            else:
                converted.append(argument)
        return getattr(lib(), name)(*converted)
    finally:
        for lease in borrowed:
            lease.give_back()


def fill_ids(run, operation, *, capacity=0, count_type=ctypes.c_uint64):
    """Runs a caller-buffer listing, growing the buffer to the size it asks for.

    ``run(buffer, capacity, count_ref)`` is one ABI call; a NULL buffer with
    capacity 0 is the size query.
    """
    while True:
        buffer = (ctypes.c_uint64 * capacity)() if capacity else None
        count = count_type()
        status = run(buffer, capacity, ctypes.byref(count))
        if status == Status.BUFFER_TOO_SMALL and count.value > capacity:
            capacity = count.value
            continue
        check(status, operation)
        return buffer[: count.value] if buffer is not None else []
