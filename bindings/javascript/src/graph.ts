/** The graph handle: nodes, edges, properties, store queries, snapshots and files. */
import type { Pointer } from 'bun:ffi';
import { lib } from './abi.ts';
import * as algo from './algo.ts';
import { type Batch, Kind, type KindName, type PropertyValue } from './batch.ts';
import { Status } from './errors.ts';
import {
  check,
  created,
  cstr,
  fillIds,
  Handle,
  i64,
  UINT64_MAX,
  type Unsigned,
  u64,
} from './handle.ts';
import * as walks from './walks.ts';
import { enumValue, type Filter } from './walks.ts';

export const ValueKind = { int: 0, double: 1, bool: 2, string: 3 } as const;
export type ValueKindName = keyof typeof ValueKind;
const VALUE_KIND_NAMES = Object.keys(ValueKind) as ValueKindName[];

/** Proof that a pointer was just returned by the library to this module. */
const ADOPT: unique symbol = Symbol('adopt');

/** A property graph. One writer; a snapshot() is read-only and frozen. */
export class Graph extends Handle {
  /**
   * `new Graph()` makes an empty graph. Adoption of an existing pointer is for
   * load() and snapshot() only: a second wrapper around a pointer that already
   * has an owner would release it twice.
   */
  constructor(...adoption: [] | [typeof ADOPT, Pointer]) {
    if (adoption.length > 0 && adoption[0] !== ADOPT) {
      throw new TypeError(
        'new Graph() takes no arguments; a graph comes from new Graph(), Graph.load(path) ' +
          'or graph.snapshot()',
      );
    }
    super(
      adoption[1] ??
        created('graph_lite_graph_create', (out) => lib().graph_lite_graph_create(out)),
      (pointer) => lib().graph_lite_graph_destroy(pointer),
    );
  }

  // -- files ----------------------------------------------------------------

  /** Opens a saved file as a new graph. Errors carry `offset`. */
  static load(path: string): Graph {
    const offset = new BigUint64Array(1);
    const pointer = created(
      'graph_lite_load',
      (out) => lib().graph_lite_load(cstr(path), out, offset),
      () => ({ offset: offset[0] }),
    );
    return new Graph(ADOPT, pointer);
  }

  /** Writes the graph to `path` atomically; returns the file size in bytes. */
  save(path: string): bigint {
    const offset = new BigUint64Array(1);
    const status = lib().graph_lite_save(this.pointer, cstr(path), offset);
    check(status, 'graph_lite_save', { offset: offset[0] });
    return offset[0] as bigint;
  }

  // -- nodes and edges ------------------------------------------------------

  addNode(tag: Unsigned): bigint {
    return this.#read('graph_lite_add_node', (out) =>
      lib().graph_lite_add_node(this.pointer, u64(tag, 'tag'), out),
    );
  }

  /** Removes a node, its incident edges and their properties. */
  removeNode(node: Unsigned): void {
    check(lib().graph_lite_remove_node(this.pointer, u64(node, 'node')), 'graph_lite_remove_node');
  }

  nodeTag(node: Unsigned): bigint {
    return this.#read('graph_lite_node_tag', (out) =>
      lib().graph_lite_node_tag(this.pointer, u64(node, 'node'), out),
    );
  }

  addEdge(source: Unsigned, target: Unsigned, tag: Unsigned): bigint {
    return this.#read('graph_lite_add_edge', (out) =>
      lib().graph_lite_add_edge(
        this.pointer,
        u64(source, 'source'),
        u64(target, 'target'),
        u64(tag, 'tag'),
        out,
      ),
    );
  }

  removeEdge(edge: Unsigned): void {
    check(lib().graph_lite_remove_edge(this.pointer, u64(edge, 'edge')), 'graph_lite_remove_edge');
  }

  edgeInfo(edge: Unsigned): { source: bigint; target: bigint; tag: bigint } {
    const [source, target, tag] = [
      new BigUint64Array(1),
      new BigUint64Array(1),
      new BigUint64Array(1),
    ];
    const status = lib().graph_lite_edge_info(this.pointer, u64(edge, 'edge'), source, target, tag);
    check(status, 'graph_lite_edge_info');
    return { source: source[0] as bigint, target: target[0] as bigint, tag: tag[0] as bigint };
  }

  get nodeCount(): number {
    return Number(lib().graph_lite_node_count(this.pointer));
  }

  get edgeCount(): number {
    return Number(lib().graph_lite_edge_count(this.pointer));
  }

  // -- store queries --------------------------------------------------------

  /** Ids of the edges leaving `node`, ascending. */
  outEdges(node: Unsigned): bigint[] {
    const id = u64(node, 'node');
    return fillIds('graph_lite_out_edges', (buffer, capacity, count) =>
      lib().graph_lite_out_edges(this.pointer, id, buffer, capacity, count),
    );
  }

  /** Ids of the edges entering `node`, ascending. */
  inEdges(node: Unsigned): bigint[] {
    const id = u64(node, 'node');
    return fillIds('graph_lite_in_edges', (buffer, capacity, count) =>
      lib().graph_lite_in_edges(this.pointer, id, buffer, capacity, count),
    );
  }

  outDegree(node: Unsigned): number {
    return Number(
      this.#read('graph_lite_node_out_degree', (out) =>
        lib().graph_lite_node_out_degree(this.pointer, u64(node, 'node'), out),
      ),
    );
  }

  inDegree(node: Unsigned): number {
    return Number(
      this.#read('graph_lite_node_in_degree', (out) =>
        lib().graph_lite_node_in_degree(this.pointer, u64(node, 'node'), out),
      ),
    );
  }

  /** Neighbor node ids along outgoing edges, in unspecified order. */
  outNeighbors(node: Unsigned): bigint[] {
    const id = u64(node, 'node');
    return fillIds('graph_lite_node_out_neighbors', (buffer, capacity, count) =>
      lib().graph_lite_node_out_neighbors(this.pointer, id, buffer, capacity, count),
    );
  }

  /** Neighbor node ids along incoming edges, in unspecified order. */
  inNeighbors(node: Unsigned): bigint[] {
    const id = u64(node, 'node');
    return fillIds('graph_lite_node_in_neighbors', (buffer, capacity, count) =>
      lib().graph_lite_node_in_neighbors(this.pointer, id, buffer, capacity, count),
    );
  }

  /** Footprint estimate in bytes. */
  memoryUsage(): number {
    return Number(
      this.#read('graph_lite_graph_memory_usage', (out) =>
        lib().graph_lite_graph_memory_usage(this.pointer, out),
      ),
    );
  }

  // -- properties -----------------------------------------------------------

  /** Stores `value` under `key`: bigint as an integer, number as a double. */
  setProperty(kind: KindName, owner: Unsigned, key: string, value: PropertyValue): void {
    const args = [
      this.pointer,
      enumValue(Kind, kind, 'kind'),
      u64(owner, 'owner'),
      cstr(key),
    ] as const;
    switch (typeof value) {
      case 'bigint':
        check(lib().graph_lite_set_int(...args, i64(value, 'value')), 'graph_lite_set_int');
        break;
      case 'number':
        check(lib().graph_lite_set_double(...args, value), 'graph_lite_set_double');
        break;
      case 'boolean':
        check(lib().graph_lite_set_bool(...args, value ? 1 : 0), 'graph_lite_set_bool');
        break;
      case 'string':
        check(lib().graph_lite_set_string(...args, cstr(value)), 'graph_lite_set_string');
        break;
      default:
        throw new TypeError(
          `a property value is a bigint, number, boolean or string; got ${typeof value}`,
        );
    }
  }

  propertyKind(kind: KindName, owner: Unsigned, key: string): ValueKindName {
    const out = new Int32Array(1);
    const status = lib().graph_lite_property_kind(
      this.pointer,
      enumValue(Kind, kind, 'kind'),
      u64(owner, 'owner'),
      cstr(key),
      out,
    );
    check(status, 'graph_lite_property_kind');
    const name = VALUE_KIND_NAMES[out[0] as number];
    if (name === undefined) throw new RangeError(`unknown value kind ${out[0]} for '${key}'`);
    return name;
  }

  /** Reads a property: an integer as bigint, a double as number. Missing throws NotFoundError. */
  getProperty(kind: KindName, owner: Unsigned, key: string): PropertyValue {
    const valueKind = this.propertyKind(kind, owner, key);
    const args = [this.pointer, Kind[kind], u64(owner, 'owner'), cstr(key)] as const;
    switch (valueKind) {
      case 'int': {
        const out = new BigInt64Array(1);
        check(lib().graph_lite_get_int(...args, out), 'graph_lite_get_int');
        return out[0] as bigint;
      }
      case 'double': {
        const out = new Float64Array(1);
        check(lib().graph_lite_get_double(...args, out), 'graph_lite_get_double');
        return out[0] as number;
      }
      case 'bool': {
        const out = new Int32Array(1);
        check(lib().graph_lite_get_bool(...args, out), 'graph_lite_get_bool');
        return out[0] === 1;
      }
      case 'string': {
        const length = new BigUint64Array(1);
        const probe = lib().graph_lite_get_string(...args, null, 0n, length);
        if (probe !== Status.bufferTooSmall) check(probe, 'graph_lite_get_string');
        const buffer = new Uint8Array(Number(length[0]) + 1);
        const status = lib().graph_lite_get_string(...args, buffer, BigInt(buffer.length), length);
        check(status, 'graph_lite_get_string');
        return new TextDecoder('utf-8', { ignoreBOM: true }).decode(
          buffer.subarray(0, Number(length[0])),
        );
      }
    }
  }

  removeProperty(kind: KindName, owner: Unsigned, key: string): void {
    const status = lib().graph_lite_remove_property(
      this.pointer,
      enumValue(Kind, kind, 'kind'),
      u64(owner, 'owner'),
      cstr(key),
    );
    check(status, 'graph_lite_remove_property');
  }

  // -- cursors, walks and paths ---------------------------------------------

  cursor(kind: walks.CursorKindName, node: Unsigned = 0): walks.Cursor {
    return new walks.Cursor(this, kind, node);
  }

  /** Every node id, ascending. */
  nodes(): walks.Cursor {
    return this.cursor('nodes');
  }

  /** Every edge id, ascending. */
  edges(): walks.Cursor {
    return this.cursor('edges');
  }

  /** Walks from `start`. Filter by one tag each, or by a Filter. */
  traverse(start: Unsigned, options?: walks.TraverseOptions): walks.Traversal {
    return new walks.Traversal(this, start, options);
  }

  /** One admissible path as node ids, or null when there is none. */
  anyPath(
    start: Unsigned,
    target: Unsigned,
    options?: Omit<walks.PathOptions, 'filter'>,
  ): bigint[] | null {
    return walks.anyPath(this, start, target, options);
  }

  /** A path with the fewest edges, or null when there is none. */
  shortestPath(start: Unsigned, target: Unsigned, options?: walks.PathOptions): bigint[] | null {
    return walks.shortestPath(this, start, target, options);
  }

  // -- snapshots, reservations, batches, compaction -------------------------

  /** A read-only graph frozen now. It may outlive this graph; close it too. */
  snapshot(): Graph {
    return new Graph(
      ADOPT,
      created('graph_lite_snapshot', (out) => lib().graph_lite_snapshot(this.pointer, out)),
    );
  }

  /** Reserves `count` consecutive node ids for a batch; returns the first. */
  reserveNodeIds(count: Unsigned): bigint {
    return this.#read('graph_lite_reserve_node_ids', (out) =>
      lib().graph_lite_reserve_node_ids(this.pointer, u64(count, 'count'), out),
    );
  }

  /** Reserves `count` consecutive edge ids for a batch; returns the first. */
  reserveEdgeIds(count: Unsigned): bigint {
    return this.#read('graph_lite_reserve_edge_ids', (out) =>
      lib().graph_lite_reserve_edge_ids(this.pointer, u64(count, 'count'), out),
    );
  }

  /** Applies a batch, all or nothing. A refusal carries `batchIndex`. */
  apply(batch: Batch): void {
    const index = BigUint64Array.of(UINT64_MAX);
    const status = lib().graph_lite_batch_apply(this.pointer, batch.pointer, index);
    check(status, 'graph_lite_batch_apply', {
      batchIndex: index[0] === UINT64_MAX ? undefined : index[0],
    });
  }

  compactionDebt(): number {
    const out = new Float64Array(1);
    check(lib().graph_lite_compaction_debt(this.pointer, out), 'graph_lite_compaction_debt');
    return out[0] as number;
  }

  /** Builds a compacted base on the calling thread; the next write installs it. */
  compact(): void {
    check(lib().graph_lite_compact(this.pointer), 'graph_lite_compact');
  }

  // -- algorithms -----------------------------------------------------------

  /** Scores by node id. `seeds` makes it personalized PageRank. */
  pagerank(options?: algo.PagerankOptions): Map<bigint, number> {
    return algo.pagerank(this, options);
  }

  /** Each node's component, named by its smallest node id. */
  stronglyConnectedComponents(filter?: Filter): algo.Partition {
    return algo.stronglyConnectedComponents(this, filter);
  }

  /** As strongly connected, with edge direction ignored. */
  weaklyConnectedComponents(filter?: Filter): algo.Partition {
    return algo.weaklyConnectedComponents(this, filter);
  }

  /** Communities by label propagation. */
  labelPropagation(options?: { filter?: Filter; maxIterations?: number }): algo.Partition {
    return algo.labelPropagation(this, options);
  }

  /** For each start, how many distinct nodes are within `maxHops` steps. */
  kHopCount(starts: Iterable<Unsigned>, options?: algo.KHopOptions): number[] {
    return algo.kHopCount(this, starts, options);
  }

  #read(operation: string, call: (out: BigUint64Array) => number): bigint {
    const out = new BigUint64Array(1);
    check(call(out), operation);
    return out[0] as bigint;
  }
}
