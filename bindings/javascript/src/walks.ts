/** Cursors, traversals, tag-set filters and path queries. */
import { lib } from './abi.ts';
import { NoPathError, Status } from './errors.ts';
import { check, created, fillIds, Handle, UINT64_MAX, type Unsigned, u64 } from './handle.ts';

export const CursorKind = {
  nodes: 0,
  edges: 1,
  outEdges: 2,
  inEdges: 3,
  outNeighbors: 4,
  inNeighbors: 5,
} as const;
export const Order = { breadthFirst: 0, depthFirst: 1 } as const;
export const Direction = { forward: 0, reverse: 1 } as const;

export type CursorKindName = keyof typeof CursorKind;
export type OrderName = keyof typeof Order;
export type DirectionName = keyof typeof Direction;

/** Looks a name up in an enum table, naming the choices when it is not one. */
export function enumValue<T extends Record<string, number>>(
  table: T,
  name: keyof T,
  what: string,
): number {
  const value = table[name];
  if (value === undefined) {
    throw new RangeError(`${what} is one of ${Object.keys(table).join(', ')}; got ${String(name)}`);
  }
  return value;
}

/** A set of admitted node tags and admitted edge tags. Empty admits all. */
export class Filter extends Handle {
  constructor(tags: { nodeTags?: Iterable<Unsigned>; edgeTags?: Iterable<Unsigned> } = {}) {
    super(
      created('graph_lite_filter_create', (out) => lib().graph_lite_filter_create(out)),
      (pointer) => lib().graph_lite_filter_destroy(pointer),
    );
    for (const tag of tags.nodeTags ?? []) this.addNodeTag(tag);
    for (const tag of tags.edgeTags ?? []) this.addEdgeTag(tag);
  }

  addNodeTag(tag: Unsigned): this {
    const status = lib().graph_lite_filter_add_node_tag(this.pointer, u64(tag, 'tag'));
    check(status, 'graph_lite_filter_add_node_tag');
    return this;
  }

  addEdgeTag(tag: Unsigned): this {
    const status = lib().graph_lite_filter_add_edge_tag(this.pointer, u64(tag, 'tag'));
    check(status, 'graph_lite_filter_add_edge_tag');
    return this;
  }
}

/** Yields ids from a handle whose next() ends with the END status. */
abstract class IdStream extends Handle implements IterableIterator<bigint> {
  readonly #out = new BigUint64Array(1);

  protected abstract advance(out: BigUint64Array): number;
  protected abstract readonly nextName: string;

  next(): IteratorResult<bigint, undefined> {
    const status = this.advance(this.#out);
    if (status === Status.end) return { done: true, value: undefined };
    check(status, this.nextName);
    return { done: false, value: this.#out[0] as bigint };
  }

  [Symbol.iterator](): this {
    return this;
  }
}

/** Ids copied at open: independent of later changes to the graph. */
export class Cursor extends IdStream {
  protected readonly nextName = 'graph_lite_cursor_next';

  constructor(graph: Handle, kind: CursorKindName, node: Unsigned = 0) {
    const code = enumValue(CursorKind, kind, 'cursor kind');
    const id = u64(node, 'node');
    super(
      created('graph_lite_cursor_open', (out) =>
        lib().graph_lite_cursor_open(graph.pointer, code, id, out),
      ),
      (pointer) => lib().graph_lite_cursor_destroy(pointer),
    );
  }

  protected advance(out: BigUint64Array): number {
    return lib().graph_lite_cursor_next(this.pointer, out);
  }

  /** Every remaining id as an array, in one call. */
  drain(): bigint[] {
    return fillIds('graph_lite_cursor_drain', (buffer, capacity, count) =>
      lib().graph_lite_cursor_drain(this.pointer, buffer, capacity, count),
    );
  }
}

export interface TagChoice {
  /** Admit only nodes with exactly this tag (the start is always admitted). */
  nodeTag?: Unsigned;
  /** Follow only edges with exactly this tag. */
  edgeTag?: Unsigned;
  /** A tag-set filter, in place of nodeTag / edgeTag. */
  filter?: Filter;
}

export interface TraverseOptions extends TagChoice {
  order?: OrderName;
  direction?: DirectionName;
  maxDepth?: Unsigned;
  maxResults?: Unsigned;
}

export interface PathOptions extends TagChoice {
  direction?: DirectionName;
}

/** The four single-tag filter arguments: flag, tag, flag, tag. */
type SingleTags = [number, bigint, number, bigint];

/**
 * A caller's tag choice read ONCE into plain values. Options may be getters
 * that run caller code; everything is resolved here, before any native handle
 * is borrowed, so that code cannot close a handle a call is about to use.
 */
function resolveTags(options: TagChoice): { filter?: Filter; single: SingleTags } {
  const { nodeTag, edgeTag, filter } = options;
  if (filter && (nodeTag !== undefined || edgeTag !== undefined)) {
    throw new TypeError('pass either filter or nodeTag/edgeTag, not both');
  }
  return {
    filter,
    single: [
      nodeTag === undefined ? 0 : 1,
      u64(nodeTag ?? 0, 'nodeTag'),
      edgeTag === undefined ? 0 : 1,
      u64(edgeTag ?? 0, 'edgeTag'),
    ],
  };
}

/** Node ids of a walk computed at open. Created by Graph.traverse. */
export class Traversal extends IdStream {
  protected readonly nextName = 'graph_lite_traversal_next';

  constructor(graph: Handle, start: Unsigned, options: TraverseOptions = {}) {
    const { filter, single } = resolveTags(options);
    const from = u64(start, 'start');
    const order = enumValue(Order, options.order ?? 'breadthFirst', 'order');
    const direction = enumValue(Direction, options.direction ?? 'forward', 'direction');
    const depth = u64(options.maxDepth ?? UINT64_MAX, 'maxDepth');
    const results = u64(options.maxResults ?? UINT64_MAX, 'maxResults');
    const pointer = filter
      ? created('graph_lite_traversal_open_filtered', (out) =>
          lib().graph_lite_traversal_open_filtered(
            graph.pointer,
            from,
            order,
            direction,
            filter.pointer,
            depth,
            results,
            out,
          ),
        )
      : created('graph_lite_traversal_open', (out) =>
          lib().graph_lite_traversal_open(
            graph.pointer,
            from,
            order,
            direction,
            ...single,
            depth,
            results,
            out,
          ),
        );
    super(pointer, (released) => lib().graph_lite_traversal_destroy(released));
  }

  protected advance(out: BigUint64Array): number {
    return lib().graph_lite_traversal_next(this.pointer, out);
  }

  /** True when a depth or result limit cut the walk short. */
  get partial(): boolean {
    const out = new Int32Array(1);
    check(lib().graph_lite_traversal_partial(this.pointer, out), 'graph_lite_traversal_partial');
    return out[0] === 1;
  }
}

function path(
  operation: string,
  call: (buffer: BigUint64Array | null, capacity: bigint, count: BigUint64Array) => number,
): bigint[] | null {
  try {
    return fillIds(operation, call, 16);
  } catch (error) {
    if (error instanceof NoPathError) return null;
    throw error;
  }
}

/** One admissible path as node ids, or null when there is none. */
export function anyPath(
  graph: Handle,
  start: Unsigned,
  target: Unsigned,
  options: Omit<PathOptions, 'filter'> = {},
): bigint[] | null {
  // One read of the options decides both: the ABI has no filtered any-path,
  // and ignoring a filter would return a path it excludes.
  const { filter, single } = resolveTags(options);
  if (filter !== undefined) {
    throw new TypeError(
      'anyPath takes nodeTag/edgeTag only; for a Filter use shortestPath, which has a filtered form',
    );
  }
  const direction = enumValue(Direction, options.direction ?? 'forward', 'direction');
  const [from, to] = [u64(start, 'start'), u64(target, 'target')];
  return path('graph_lite_any_path', (buffer, capacity, count) =>
    lib().graph_lite_any_path(
      graph.pointer,
      from,
      to,
      direction,
      ...single,
      buffer,
      capacity,
      count,
    ),
  );
}

/** A path with the fewest edges, or null when there is none. */
export function shortestPath(
  graph: Handle,
  start: Unsigned,
  target: Unsigned,
  options: PathOptions = {},
): bigint[] | null {
  const { filter, single } = resolveTags(options);
  const direction = enumValue(Direction, options.direction ?? 'forward', 'direction');
  const [from, to] = [u64(start, 'start'), u64(target, 'target')];
  if (filter) {
    return path('graph_lite_shortest_path_filtered', (buffer, capacity, count) =>
      lib().graph_lite_shortest_path_filtered(
        graph.pointer,
        from,
        to,
        direction,
        filter.pointer,
        buffer,
        capacity,
        count,
      ),
    );
  }
  return path('graph_lite_shortest_path', (buffer, capacity, count) =>
    lib().graph_lite_shortest_path(
      graph.pointer,
      from,
      to,
      direction,
      ...single,
      buffer,
      capacity,
      count,
    ),
  );
}
