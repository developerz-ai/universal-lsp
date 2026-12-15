"""Status codes and the exceptions they become."""

import enum


class Status(enum.IntEnum):
    OK = 0
    INVALID_ARGUMENT = 1
    OUT_OF_MEMORY = 2
    NOT_FOUND = 3
    IO = 4
    CORRUPT = 5
    VERSION_MISMATCH = 6
    BUFFER_TOO_SMALL = 7
    END = 8
    NO_PATH = 9
    UNSUPPORTED = 10
    READ_ONLY = 11


class LibraryLoadError(OSError):
    """The shared library is missing, or does not export the bound ABI."""


class ClosedError(ValueError):
    """A handle was used after close()."""


class GraphLiteError(Exception):
    """A graph-lite call returned a non-OK status.

    ``status`` is the raw integer code (a :class:`Status` member when this
    binding knows it). ``offset`` is the byte offset a save or load failed at,
    ``batch_index`` the zero-based operation a batch apply refused; both are
    None when the call reports neither.
    """

    def __init__(self, status, operation, message, *, offset=None, batch_index=None):
        try:
            self.status = Status(status)
        except ValueError:
            self.status = status
        self.operation = operation
        self.offset = offset
        self.batch_index = batch_index
        detail = ""
        if offset is not None:
            detail += f", at byte offset {offset}"
        if batch_index is not None:
            detail += f", at batch operation {batch_index}"
        super().__init__(f"{operation}: {message} (status {int(status)}{detail})")


class InvalidArgumentError(GraphLiteError):
    pass


class OutOfMemoryError(GraphLiteError):
    pass


class NotFoundError(GraphLiteError):
    pass


class IoError(GraphLiteError):
    pass


class CorruptError(GraphLiteError):
    pass


class VersionMismatchError(GraphLiteError):
    pass


class BufferTooSmallError(GraphLiteError):
    pass


class NoPathError(GraphLiteError):
    pass


class UnsupportedError(GraphLiteError):
    pass


class ReadOnlyError(GraphLiteError):
    pass


_BY_STATUS = {
    Status.INVALID_ARGUMENT: InvalidArgumentError,
    Status.OUT_OF_MEMORY: OutOfMemoryError,
    Status.NOT_FOUND: NotFoundError,
    Status.IO: IoError,
    Status.CORRUPT: CorruptError,
    Status.VERSION_MISMATCH: VersionMismatchError,
    Status.BUFFER_TOO_SMALL: BufferTooSmallError,
    Status.NO_PATH: NoPathError,
    Status.UNSUPPORTED: UnsupportedError,
    Status.READ_ONLY: ReadOnlyError,
}


def check(status, operation, **detail):
    """Raises the exception for ``status`` unless it is OK."""
    if status == Status.OK:
        return
    from ._abi import lib  # late: _abi imports this module for LibraryLoadError

    message = lib().graph_lite_status_string(status).decode("utf-8", "replace")
    raise _BY_STATUS.get(status, GraphLiteError)(status, operation, message, **detail)
