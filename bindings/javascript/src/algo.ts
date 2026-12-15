/**
 * Whole-graph algorithms over the subgraph a filter admits.
 *
 * Every function reads its options and iterables into plain values BEFORE it
 * borrows a native handle: an options getter or an iterator runs caller code,
 * which could otherwise close a handle the call is about to use.
 */
import { lib } from './abi.ts';
import { Status } from './errors.ts';
import { check, type Handle, idArray, UINT32_MAX, type Unsigned, u32 } from './handle.ts';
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

type Values = Float32Array | BigUint64Array;

/**
 * Runs a per-node algorithm into buffers sized for the admitted nodes only,
 * and returns the map from node id to value, filled straight from the buffers.
 * `run` makes one ABI call; the first, with null buffers and capacity 0, is the
 * ABI's size query and computes nothing.
 */
function sized<V extends Values>(
  operation: string,
  allocate: (length: number) => V,
  run: (
    ids: BigUint64Array | null,
    values: V | null,
    capacity: bigint,
    count: BigUint64Array,
  ) => number,
): Map<bigint, V[number]> {
  const result = new Map<bigint, V[number]>();
  const count = new BigUint64Array(1);
  const probe = run(null, null, 0n, count);
  if (probe !== Status.bufferTooSmall) {
    check(probe, operation);
    return result;
  }
  const capacity = Number(count[0]);
  const ids = new BigUint64Array(capacity);
  const values = allocate(capacity);
  check(run(ids, values, BigInt(capacity), count), operation);
  const found = Number(count[0]);
  for (let i = 0; i < found; i++) result.set(ids[i] as bigint, values[i] as V[number]);
  return result;
}

/** Scores by node id. */
export function pagerank(graph: Handle, options: PagerankOptions = {}): Map<bigint, number> {
  const filter = options.filter;
  const damping = options.damping ?? 0.85;
  const rounds = u32(options.maxIterations ?? 100, 'maxIterations');
  const tolerance = options.tolerance ?? 1e-6;
  const seeds = idArray(options.seeds ?? []);
  return sized(
    'graph_lite_pagerank',
    (length) => new Float32Array(length),
    (...buffers) =>
      lib().graph_lite_pagerank(
        graph.pointer,
        filter?.pointer ?? null,
        damping,
        rounds,
        tolerance,
        seeds,
        BigInt(seeds?.length ?? 0),
        ...buffers,
      ),
  );
}

type PartitionCall = (
  ids: BigUint64Array | null,
  labels: BigUint64Array | null,
  capacity: bigint,
  count: BigUint64Array,
  groups: BigUint64Array,
) => number;

function partition(operation: string, call: PartitionCall): Partition {
  const groups = new BigUint64Array(1);
  const labels = sized(
    operation,
    (length) => new BigUint64Array(length),
    (...buffers) => call(...buffers, groups),
  );
  return { labels, count: Number(groups[0]) };
}

/** Each node's component, named by its smallest node id. */
export function stronglyConnectedComponents(graph: Handle, filter?: Filter): Partition {
  return partition('graph_lite_scc', (...buffers) =>
    lib().graph_lite_scc(graph.pointer, filter?.pointer ?? null, ...buffers),
  );
}

/** As strongly connected, with edge direction ignored. */
export function weaklyConnectedComponents(graph: Handle, filter?: Filter): Partition {
  return partition('graph_lite_wcc', (...buffers) =>
    lib().graph_lite_wcc(graph.pointer, filter?.pointer ?? null, ...buffers),
  );
}

/** Communities by label propagation. */
export function labelPropagation(
  graph: Handle,
  options: { filter?: Filter; maxIterations?: number } = {},
): Partition {
  const filter = options.filter;
  const rounds = u32(options.maxIterations ?? 100, 'maxIterations');
  return partition('graph_lite_label_propagation', (...buffers) =>
    lib().graph_lite_label_propagation(graph.pointer, filter?.pointer ?? null, rounds, ...buffers),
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
  graph: Handle,
  starts: Iterable<Unsigned>,
  options: KHopOptions = {},
): number[] {
  const filter = options.filter;
  const direction = enumValue(Direction, options.direction ?? 'forward', 'direction');
  const hops = u32(options.maxHops ?? UINT32_MAX, 'maxHops');
  const startIds = idArray(starts);
  if (startIds === null) return [];
  const counts = new BigUint64Array(startIds.length);
  const status = lib().graph_lite_k_hop_count(
    graph.pointer,
    filter?.pointer ?? null,
    direction,
    startIds,
    BigInt(startIds.length),
    hops,
    counts,
  );
  check(status, 'graph_lite_k_hop_count');
  return Array.from(counts, Number);
}
