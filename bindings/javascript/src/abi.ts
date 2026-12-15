/**
 * The graph-lite C ABI as bun:ffi sees it: one table, bound eagerly at load.
 *
 * SIGNATURES is checked against graph-lite.h by
 * tests/graph-lite/bindings/abi_coverage.test.ts — every exported entry point
 * must be here with the same parameter widths, and nothing stale may remain.
 */
import { dlopen, FFIType } from 'bun:ffi';
import { existsSync, realpathSync } from 'node:fs';
import { LibraryLoadError } from './errors.ts';

export const LIBRARY_ENV = 'GRAPH_LITE_LIBRARY';

const VOID = FFIType.void;
const PTR = FFIType.ptr;
/** A NUL-terminated string: sent as a buffer, read back with CString. */
const STR = FFIType.ptr;
const I32 = FFIType.i32;
const U16 = FFIType.u16;
const U32 = FFIType.u32;
const U64 = FFIType.u64;
const I64 = FFIType.i64;
const F64 = FFIType.f64;
const USIZE = FFIType.usize;

export const SIGNATURES = {
  graph_lite_pagerank: {
    args: [PTR, PTR, F64, U32, F64, PTR, U64, PTR, PTR, U64, PTR],
    returns: I32,
  },
  graph_lite_scc: { args: [PTR, PTR, PTR, PTR, U64, PTR, PTR], returns: I32 },
  graph_lite_wcc: { args: [PTR, PTR, PTR, PTR, U64, PTR, PTR], returns: I32 },
  graph_lite_label_propagation: { args: [PTR, PTR, U32, PTR, PTR, U64, PTR, PTR], returns: I32 },
  graph_lite_k_hop_count: { args: [PTR, PTR, I32, PTR, U64, U32, PTR], returns: I32 },
  graph_lite_snapshot: { args: [PTR, PTR], returns: I32 },
  graph_lite_reserve_node_ids: { args: [PTR, U64, PTR], returns: I32 },
  graph_lite_reserve_edge_ids: { args: [PTR, U64, PTR], returns: I32 },
  graph_lite_batch_create: { args: [PTR], returns: I32 },
  graph_lite_batch_destroy: { args: [PTR], returns: VOID },
  graph_lite_batch_size: { args: [PTR], returns: U64 },
  graph_lite_batch_add_node: { args: [PTR, U64, U64], returns: I32 },
  graph_lite_batch_add_edge: { args: [PTR, U64, U64, U64, U64], returns: I32 },
  graph_lite_batch_remove_node: { args: [PTR, U64], returns: I32 },
  graph_lite_batch_remove_edge: { args: [PTR, U64], returns: I32 },
  graph_lite_batch_set_int: { args: [PTR, I32, U64, STR, I64], returns: I32 },
  graph_lite_batch_set_double: { args: [PTR, I32, U64, STR, F64], returns: I32 },
  graph_lite_batch_set_bool: { args: [PTR, I32, U64, STR, I32], returns: I32 },
  graph_lite_batch_set_string: { args: [PTR, I32, U64, STR, STR], returns: I32 },
  graph_lite_batch_apply: { args: [PTR, PTR, PTR], returns: I32 },
  graph_lite_compaction_debt: { args: [PTR, PTR], returns: I32 },
  graph_lite_compact: { args: [PTR], returns: I32 },
  graph_lite_version: { args: [PTR, PTR, PTR], returns: VOID },
  graph_lite_check_version: { args: [I32, I32, I32], returns: I32 },
  graph_lite_version_string: { args: [], returns: STR },
  graph_lite_status_string: { args: [I32], returns: STR },
  graph_lite_graph_create: { args: [PTR], returns: I32 },
  graph_lite_graph_destroy: { args: [PTR], returns: VOID },
  graph_lite_add_node: { args: [PTR, U64, PTR], returns: I32 },
  graph_lite_remove_node: { args: [PTR, U64], returns: I32 },
  graph_lite_node_tag: { args: [PTR, U64, PTR], returns: I32 },
  graph_lite_add_edge: { args: [PTR, U64, U64, U64, PTR], returns: I32 },
  graph_lite_remove_edge: { args: [PTR, U64], returns: I32 },
  graph_lite_edge_info: { args: [PTR, U64, PTR, PTR, PTR], returns: I32 },
  graph_lite_node_count: { args: [PTR], returns: USIZE },
  graph_lite_edge_count: { args: [PTR], returns: USIZE },
  graph_lite_out_edges: { args: [PTR, U64, PTR, USIZE, PTR], returns: I32 },
  graph_lite_in_edges: { args: [PTR, U64, PTR, USIZE, PTR], returns: I32 },
  graph_lite_node_out_degree: { args: [PTR, U64, PTR], returns: I32 },
  graph_lite_node_in_degree: { args: [PTR, U64, PTR], returns: I32 },
  graph_lite_node_out_neighbors: { args: [PTR, U64, PTR, U64, PTR], returns: I32 },
  graph_lite_node_in_neighbors: { args: [PTR, U64, PTR, U64, PTR], returns: I32 },
  graph_lite_graph_memory_usage: { args: [PTR, PTR], returns: I32 },
  graph_lite_format_version: { args: [], returns: U16 },
  graph_lite_save: { args: [PTR, STR, PTR], returns: I32 },
  graph_lite_load: { args: [STR, PTR, PTR], returns: I32 },
  graph_lite_set_int: { args: [PTR, I32, U64, STR, I64], returns: I32 },
  graph_lite_set_double: { args: [PTR, I32, U64, STR, F64], returns: I32 },
  graph_lite_set_bool: { args: [PTR, I32, U64, STR, I32], returns: I32 },
  graph_lite_set_string: { args: [PTR, I32, U64, STR, STR], returns: I32 },
  graph_lite_property_kind: { args: [PTR, I32, U64, STR, PTR], returns: I32 },
  graph_lite_get_int: { args: [PTR, I32, U64, STR, PTR], returns: I32 },
  graph_lite_get_double: { args: [PTR, I32, U64, STR, PTR], returns: I32 },
  graph_lite_get_bool: { args: [PTR, I32, U64, STR, PTR], returns: I32 },
  graph_lite_get_string: { args: [PTR, I32, U64, STR, PTR, USIZE, PTR], returns: I32 },
  graph_lite_remove_property: { args: [PTR, I32, U64, STR], returns: I32 },
  graph_lite_cursor_open: { args: [PTR, I32, U64, PTR], returns: I32 },
  graph_lite_cursor_next: { args: [PTR, PTR], returns: I32 },
  graph_lite_cursor_drain: { args: [PTR, PTR, U64, PTR], returns: I32 },
  graph_lite_cursor_destroy: { args: [PTR], returns: VOID },
  graph_lite_traversal_open: {
    args: [PTR, U64, I32, I32, I32, U64, I32, U64, U64, U64, PTR],
    returns: I32,
  },
  graph_lite_traversal_next: { args: [PTR, PTR], returns: I32 },
  graph_lite_traversal_partial: { args: [PTR, PTR], returns: I32 },
  graph_lite_traversal_destroy: { args: [PTR], returns: VOID },
  graph_lite_any_path: {
    args: [PTR, U64, U64, I32, I32, U64, I32, U64, PTR, U64, PTR],
    returns: I32,
  },
  graph_lite_shortest_path: {
    args: [PTR, U64, U64, I32, I32, U64, I32, U64, PTR, U64, PTR],
    returns: I32,
  },
  graph_lite_filter_create: { args: [PTR], returns: I32 },
  graph_lite_filter_destroy: { args: [PTR], returns: VOID },
  graph_lite_filter_add_node_tag: { args: [PTR, U64], returns: I32 },
  graph_lite_filter_add_edge_tag: { args: [PTR, U64], returns: I32 },
  graph_lite_traversal_open_filtered: {
    args: [PTR, U64, I32, I32, PTR, U64, U64, PTR],
    returns: I32,
  },
  graph_lite_shortest_path_filtered: {
    args: [PTR, U64, U64, I32, PTR, PTR, U64, PTR],
    returns: I32,
  },
} as const;

type Library = ReturnType<typeof dlopen<typeof SIGNATURES>>['symbols'];

let library: Library | undefined;
let libraryPath: string | undefined;

function defaultName(): string {
  if (process.platform === 'darwin') return 'libgraph-lite.dylib';
  if (process.platform === 'win32') return 'graph-lite.dll';
  return 'libgraph-lite.so';
}

/**
 * What to hand the loader. An EXPLICIT path — the argument or the environment
 * variable — is canonicalized, so two spellings of one file compare equal. The
 * fallback name is passed through untouched: resolving it here would find a
 * same-named file in the working directory, which the platform loader's search
 * deliberately does not.
 */
function targetFor(path?: string): string {
  const explicit = path ?? process.env[LIBRARY_ENV];
  if (explicit === undefined || explicit === '') return defaultName();
  return existsSync(explicit) ? realpathSync(explicit) : explicit;
}

/**
 * Loads the shared library and binds every entry point, once per process.
 * `path` wins, then $GRAPH_LITE_LIBRARY, then the platform loader's own search
 * for the default name. Called implicitly on first use. Naming the bound
 * library again is a no-op; naming another one throws, because live handles
 * belong to the library that made them.
 */
export function loadLibrary(path?: string): Library {
  const target = targetFor(path);
  if (library !== undefined) {
    if (target === libraryPath) return library;
    throw new LibraryLoadError(
      `graph-lite is already bound to '${libraryPath}' in this process; cannot load ` +
        `'${target}' as well. Choose the library before the first graph-lite call.`,
    );
  }
  try {
    library = dlopen(target, SIGNATURES).symbols;
  } catch (error) {
    throw new LibraryLoadError(
      `cannot load the graph-lite shared library '${target}', or it does not export the ` +
        `whole ABI this binding binds: ${(error as Error).message}. Set ${LIBRARY_ENV} to the ` +
        'full path of a matching build or call loadLibrary(path).',
    );
  }
  libraryPath = target;
  return library;
}

/** The bound library's path, or undefined before the first load. */
export function boundLibraryPath(): string | undefined {
  return libraryPath;
}

export function lib(): Library {
  return library ?? loadLibrary();
}
