/** An ordered list of writes recorded off-graph and applied all or nothing. */
import { lib } from './abi.ts';
import { check, created, cstr, Handle, i64, type Unsigned, u64 } from './handle.ts';
import { enumValue } from './walks.ts';

export const Kind = { node: 0, edge: 1 } as const;
export type KindName = keyof typeof Kind;

/** bigint is stored as an integer, number as a double. */
export type PropertyValue = bigint | number | boolean | string;

/**
 * Build on any one thread, then Graph.apply. Reusable after apply. Added ids
 * must come from Graph.reserveNodeIds / reserveEdgeIds on the graph the batch
 * is applied to.
 */
export class Batch extends Handle {
  constructor() {
    super(
      created('graph_lite_batch_create', (out) => lib().graph_lite_batch_create(out)),
      (pointer) => lib().graph_lite_batch_destroy(pointer),
    );
  }

  /** Number of operations recorded. */
  get size(): number {
    return Number(lib().graph_lite_batch_size(this.pointer));
  }

  addNode(node: Unsigned, tag: Unsigned): this {
    const status = lib().graph_lite_batch_add_node(
      this.pointer,
      u64(node, 'node'),
      u64(tag, 'tag'),
    );
    return this.#recorded(status, 'graph_lite_batch_add_node');
  }

  addEdge(edge: Unsigned, source: Unsigned, target: Unsigned, tag: Unsigned): this {
    const status = lib().graph_lite_batch_add_edge(
      this.pointer,
      u64(edge, 'edge'),
      u64(source, 'source'),
      u64(target, 'target'),
      u64(tag, 'tag'),
    );
    return this.#recorded(status, 'graph_lite_batch_add_edge');
  }

  removeNode(node: Unsigned): this {
    const status = lib().graph_lite_batch_remove_node(this.pointer, u64(node, 'node'));
    return this.#recorded(status, 'graph_lite_batch_remove_node');
  }

  removeEdge(edge: Unsigned): this {
    const status = lib().graph_lite_batch_remove_edge(this.pointer, u64(edge, 'edge'));
    return this.#recorded(status, 'graph_lite_batch_remove_edge');
  }

  /** Records a property write; the JavaScript type picks the value kind. */
  setProperty(kind: KindName, owner: Unsigned, key: string, value: PropertyValue): this {
    const args = [
      this.pointer,
      enumValue(Kind, kind, 'kind'),
      u64(owner, 'owner'),
      cstr(key),
    ] as const;
    switch (typeof value) {
      case 'bigint':
        return this.#recorded(
          lib().graph_lite_batch_set_int(...args, i64(value, 'value')),
          'graph_lite_batch_set_int',
        );
      case 'number':
        return this.#recorded(
          lib().graph_lite_batch_set_double(...args, value),
          'graph_lite_batch_set_double',
        );
      case 'boolean':
        return this.#recorded(
          lib().graph_lite_batch_set_bool(...args, value ? 1 : 0),
          'graph_lite_batch_set_bool',
        );
      case 'string':
        return this.#recorded(
          lib().graph_lite_batch_set_string(...args, cstr(value)),
          'graph_lite_batch_set_string',
        );
      default:
        throw new TypeError(
          `a property value is a bigint, number, boolean or string; got ${typeof value}`,
        );
    }
  }

  #recorded(status: number, operation: string): this {
    check(status, operation);
    return this;
  }
}
