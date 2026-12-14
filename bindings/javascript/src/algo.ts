/** Whole-graph algorithms over the subgraph a filter admits. */
import type { Pointer } from 'bun:ffi';
import { lib } from './abi.ts';
import { check, idArray, UINT32_MAX, type Unsigned, u32 } from './handle.ts';
import { Direction, type DirectionName, enumValue, type Filter } from './walks.ts';

/**
 * `labels` maps each node id to its group's label (a node id); `count` is the
 * number of distinct groups.
 */
export interface Partition {
  labels: Map<bigint, bigint>;
  count: number;
}

export interface PagerankOptions {
  filter?: Filter;
  damping?: number;
  maxIterations?: number;
  tolerance?: number;
  /** Makes it personalized PageRank: teleport is uniform over these nodes. */
  seeds?: Iterable<Unsigned>;
}

function nodeCapacity(graph: Pointer): number {
  return Number(lib().graph_lite_node_count(graph));
}

/** Scores by node id. */
export function pagerank(graph: Pointer, options: PagerankOptions = {}): Map<bigint, number> {
  const capacity = nodeCapacity(graph);
  const ids = capacity === 0 ? null : new BigUint64Array(capacity);
  const scores = capacity === 0 ? null : new Float32Array(capacity);
  const seeds = idArray(options.seeds ?? []);
  const count = new BigUint64Array(1);
  const status = lib().graph_lite_pagerank(
    graph,
    options.filter?.pointer ?? null,
    options.damping ?? 0.85,
    u32(options.maxIterations ?? 100, 'maxIterations'),
    options.tolerance ?? 1e-6,
    seeds,
    BigInt(seeds?.length ?? 0),
    ids,
    scores,
    BigInt(capacity),
    count,
  );
  check(status, 'graph_lite_pagerank');
  const result = new Map<bigint, number>();
  for (let i = 0; i < Number(count[0]); i++) result.set(ids?.[i] ?? 0n, scores?.[i] ?? 0);
  return result;
}

type PartitionCall = (
  ids: BigUint64Array | null,
  labels: BigUint64Array | null,
  capacity: bigint,
  count: BigUint64Array,
  groups: BigUint64Array,
) => number;

function partition(graph: Pointer, operation: string, call: PartitionCall): Partition {
  const capacity = nodeCapacity(graph);
  const ids = capacity === 0 ? null : new BigUint64Array(capacity);
  const labels = capacity === 0 ? null : new BigUint64Array(capacity);
  const count = new BigUint64Array(1);
  const groups = new BigUint64Array(1);
  check(call(ids, labels, BigInt(capacity), count, groups), operation);
  const result = new Map<bigint, bigint>();
  for (let i = 0; i < Number(count[0]); i++) result.set(ids?.[i] ?? 0n, labels?.[i] ?? 0n);
  return { labels: result, count: Number(groups[0]) };
}

/** Each node's component, named by its smallest node id. */
export function stronglyConnectedComponents(graph: Pointer, filter?: Filter): Partition {
  return partition(graph, 'graph_lite_scc', (...buffers) =>
    lib().graph_lite_scc(graph, filter?.pointer ?? null, ...buffers),
  );
}

/** As strongly connected, with edge direction ignored. */
export function weaklyConnectedComponents(graph: Pointer, filter?: Filter): Partition {
  return partition(graph, 'graph_lite_wcc', (...buffers) =>
    lib().graph_lite_wcc(graph, filter?.pointer ?? null, ...buffers),
  );
}

/** Communities by label propagation. */
export function labelPropagation(
  graph: Pointer,
  options: { filter?: Filter; maxIterations?: number } = {},
): Partition {
  const rounds = u32(options.maxIterations ?? 100, 'maxIterations');
  return partition(graph, 'graph_lite_label_propagation', (...buffers) =>
    lib().graph_lite_label_propagation(graph, options.filter?.pointer ?? null, rounds, ...buffers),
  );
}

export interface KHopOptions {
  /** Unbounded reach when omitted. */
  maxHops?: number;
  direction?: DirectionName;
  filter?: Filter;
}

/** For each start, how many distinct nodes are within `maxHops` steps. */
export function kHopCount(
  graph: Pointer,
  starts: Iterable<Unsigned>,
  options: KHopOptions = {},
): number[] {
  const startIds = idArray(starts);
  if (startIds === null) return [];
  const counts = new BigUint64Array(startIds.length);
  const status = lib().graph_lite_k_hop_count(
    graph,
    options.filter?.pointer ?? null,
    enumValue(Direction, options.direction ?? 'forward', 'direction'),
    startIds,
    BigInt(startIds.length),
    u32(options.maxHops ?? UINT32_MAX, 'maxHops'),
    counts,
  );
  check(status, 'graph_lite_k_hop_count');
  return Array.from(counts, Number);
}
