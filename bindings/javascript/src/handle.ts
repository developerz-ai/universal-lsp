/** Ownership of one opaque C handle, and the argument conversions every call shares. */
import { CString, type Pointer } from 'bun:ffi';
import { lib } from './abi.ts';
import { ClosedError, ERRORS, type ErrorDetail, GraphLiteError, Status } from './errors.ts';

export const UINT32_MAX = 2 ** 32 - 1;
export const UINT64_MAX = 2n ** 64n - 1n;
const INT64_MIN = -(2n ** 63n);
const INT64_MAX = 2n ** 63n - 1n;

/** An id, a tag or a count: a non-negative integer that fits 64 bits. */
export type Unsigned = bigint | number;

function integer(value: Unsigned, low: bigint, high: bigint, what: string): bigint {
  // Checked by type first: BigInt() on anything else would run the caller's
  // valueOf in the middle of marshalling a native call.
  if (typeof value !== 'bigint' && typeof value !== 'number') {
    throw new TypeError(`${what} must be a bigint or a number, got ${typeof value}`);
  }
  if (typeof value === 'number' && !Number.isSafeInteger(value)) {
    throw new RangeError(`${what} must be an integer; ${value} is not one a number holds exactly`);
  }
  const wide = BigInt(value);
  if (wide < low || wide > high) {
    throw new RangeError(`${what} ${wide} is outside [${low}, ${high}]`);
  }
  return wide;
}

/** Refuses what the FFI would otherwise wrap silently. */
export function u64(value: Unsigned, what = 'value'): bigint {
  return integer(value, 0n, UINT64_MAX, what);
}

export function i64(value: Unsigned, what = 'value'): bigint {
  return integer(value, INT64_MIN, INT64_MAX, what);
}

export function u32(value: number, what = 'value'): number {
  return Number(integer(value, 0n, BigInt(UINT32_MAX), what));
}

/** A NUL-terminated UTF-8 copy of `text`, for a `const char*` parameter. */
export function cstr(text: string): Uint8Array {
  if (typeof text !== 'string') throw new TypeError(`expected a string, got ${typeof text}`);
  if (text.includes('\0')) {
    throw new RangeError(
      `${JSON.stringify(text)} contains a NUL; the C ABI would truncate it there`,
    );
  }
  if (!text.isWellFormed()) {
    throw new RangeError(
      `${JSON.stringify(text)} has an unpaired surrogate; UTF-8 cannot carry it, and encoding ` +
        'it as U+FFFD would collide with a real U+FFFD',
    );
  }
  return Buffer.from(`${text}\0`, 'utf8');
}

export function statusString(status: number): string {
  const text = lib().graph_lite_status_string(status);
  return text === null ? '' : new CString(text).toString();
}

/** Throws the error for `status` unless it is OK. */
export function check(status: number, operation: string, detail?: ErrorDetail): void {
  if (status === Status.ok) return;
  const Kind = ERRORS[status] ?? GraphLiteError;
  throw new Kind(status, operation, statusString(status), detail);
}

type Destroy = (pointer: Pointer | null) => void;

const registry = new FinalizationRegistry<{ pointer: Pointer; destroy: Destroy }>((held) => {
  held.destroy(held.pointer);
});

/**
 * Closes on close(), at the end of a `using` declaration, or at collection.
 * Released exactly once.
 */
export abstract class Handle implements Disposable {
  #pointer: Pointer | null;
  readonly #destroy: Destroy;

  protected constructor(pointer: Pointer, destroy: Destroy) {
    this.#pointer = pointer;
    this.#destroy = destroy;
    registry.register(this, { pointer, destroy }, this);
  }

  get closed(): boolean {
    return this.#pointer === null;
  }

  /** Releases the handle. Safe to call more than once. */
  close(): void {
    if (this.#pointer === null) return;
    const pointer = this.#pointer;
    this.#pointer = null;
    registry.unregister(this);
    this.#destroy(pointer);
  }

  [Symbol.dispose](): void {
    this.close();
  }

  /** The raw pointer, for the ABI calls made on this handle's behalf. */
  get pointer(): Pointer {
    if (this.#pointer === null) throw new ClosedError(`${this.constructor.name} is closed`);
    return this.#pointer;
  }
}

/** Runs a `create(out**)`-shaped call and returns the pointer it produced. */
export function created(
  operation: string,
  call: (out: BigUint64Array) => number,
  detail?: () => ErrorDetail,
): Pointer {
  const out = new BigUint64Array(1);
  check(call(out), operation, detail?.());
  return Number(out[0]) as Pointer;
}

/**
 * Runs a caller-buffer id listing, growing the buffer to the size it asks for.
 * `call` makes one ABI call; a null buffer with capacity 0 is the size query.
 */
export function fillIds(
  operation: string,
  call: (buffer: BigUint64Array | null, capacity: bigint, count: BigUint64Array) => number,
  capacity = 0,
): bigint[] {
  for (;;) {
    const buffer = capacity === 0 ? null : new BigUint64Array(capacity);
    const count = new BigUint64Array(1);
    const status = call(buffer, BigInt(capacity), count);
    const needed = Number(count[0]);
    if (status === Status.bufferTooSmall && needed > capacity) {
      capacity = needed;
      continue;
    }
    check(status, operation);
    return buffer === null ? [] : Array.from(buffer.subarray(0, needed));
  }
}

/** An input id array for the ABI, or null when it is empty. */
export function idArray(ids: Iterable<Unsigned>): BigUint64Array | null {
  const values = Array.from(ids, (id) => u64(id, 'id'));
  return values.length === 0 ? null : BigUint64Array.from(values);
}
