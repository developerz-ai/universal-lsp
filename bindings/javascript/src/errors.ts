/** Status codes and the errors they become. */

export const Status = {
  ok: 0,
  invalidArgument: 1,
  outOfMemory: 2,
  notFound: 3,
  io: 4,
  corrupt: 5,
  versionMismatch: 6,
  bufferTooSmall: 7,
  end: 8,
  noPath: 9,
  unsupported: 10,
  readOnly: 11,
} as const;

/** The shared library is missing, or does not export the bound ABI. */
export class LibraryLoadError extends Error {
  override name = 'LibraryLoadError';
}

/** A handle was used after close(). */
export class ClosedError extends Error {
  override name = 'ClosedError';
}

export interface ErrorDetail {
  /** The byte offset a save or load failed at. */
  offset?: bigint;
  /** The zero-based operation a batch apply refused. */
  batchIndex?: bigint;
}

/** A graph-lite call returned a non-OK status. `status` is the raw code. */
export class GraphLiteError extends Error {
  override name = 'GraphLiteError';
  readonly offset?: bigint;
  readonly batchIndex?: bigint;

  constructor(
    readonly status: number,
    readonly operation: string,
    text: string,
    detail: ErrorDetail = {},
  ) {
    let where = '';
    if (detail.offset !== undefined) where += `, at byte offset ${detail.offset}`;
    if (detail.batchIndex !== undefined) where += `, at batch operation ${detail.batchIndex}`;
    super(`${operation}: ${text} (status ${status}${where})`);
    this.offset = detail.offset;
    this.batchIndex = detail.batchIndex;
  }
}

export class InvalidArgumentError extends GraphLiteError {
  override name = 'InvalidArgumentError';
}
export class OutOfMemoryError extends GraphLiteError {
  override name = 'OutOfMemoryError';
}
export class NotFoundError extends GraphLiteError {
  override name = 'NotFoundError';
}
export class IoError extends GraphLiteError {
  override name = 'IoError';
}
export class CorruptError extends GraphLiteError {
  override name = 'CorruptError';
}
export class VersionMismatchError extends GraphLiteError {
  override name = 'VersionMismatchError';
}
export class BufferTooSmallError extends GraphLiteError {
  override name = 'BufferTooSmallError';
}
export class NoPathError extends GraphLiteError {
  override name = 'NoPathError';
}
export class UnsupportedError extends GraphLiteError {
  override name = 'UnsupportedError';
}
export class ReadOnlyError extends GraphLiteError {
  override name = 'ReadOnlyError';
}

export const ERRORS: Record<number, typeof GraphLiteError> = {
  [Status.invalidArgument]: InvalidArgumentError,
  [Status.outOfMemory]: OutOfMemoryError,
  [Status.notFound]: NotFoundError,
  [Status.io]: IoError,
  [Status.corrupt]: CorruptError,
  [Status.versionMismatch]: VersionMismatchError,
  [Status.bufferTooSmall]: BufferTooSmallError,
  [Status.noPath]: NoPathError,
  [Status.unsupported]: UnsupportedError,
  [Status.readOnly]: ReadOnlyError,
};
