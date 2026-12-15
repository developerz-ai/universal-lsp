/**
 * graph-lite for Bun: a thin, complete wrapper over the C ABI.
 *
 * The shared library is loaded with bun:ffi on first use — from
 * $GRAPH_LITE_LIBRARY when set, else by the platform loader — or explicitly
 * with loadLibrary().
 */
import { CString } from 'bun:ffi';
import { lib } from './abi.ts';
import { check, statusString } from './handle.ts';

export { boundLibraryPath, LIBRARY_ENV, loadLibrary } from './abi.ts';
export type { KHopOptions, PagerankOptions, Partition } from './algo.ts';
export { Batch, Kind, type KindName, type PropertyValue } from './batch.ts';
export * from './errors.ts';
export { Graph, ValueKind, type ValueKindName } from './graph.ts';
export type { Unsigned } from './handle.ts';
export {
  Cursor,
  CursorKind,
  type CursorKindName,
  Direction,
  type DirectionName,
  Filter,
  Order,
  type OrderName,
  type PathOptions,
  Traversal,
  type TraverseOptions,
} from './walks.ts';
export { statusString };

/** `[major, minor, patch]` of the loaded library. */
export function version(): [number, number, number] {
  const [major, minor, patch] = [new Int32Array(1), new Int32Array(1), new Int32Array(1)];
  lib().graph_lite_version(major, minor, patch);
  return [major[0] as number, minor[0] as number, patch[0] as number];
}

export function versionString(): string {
  const text = lib().graph_lite_version_string();
  return text === null ? '' : new CString(text).toString();
}

/** Throws VersionMismatchError unless the loaded library is exactly this version. */
export function checkVersion(major: number, minor: number, patch: number): void {
  check(lib().graph_lite_check_version(major, minor, patch), 'graph_lite_check_version');
}

/** The on-disk format version the loaded library writes and accepts. */
export function formatVersion(): number {
  return lib().graph_lite_format_version();
}
