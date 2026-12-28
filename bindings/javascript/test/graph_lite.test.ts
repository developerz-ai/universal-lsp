/**
 * Exercises the whole wrapper against the real shared library.
 *   GRAPH_LITE_LIBRARY=/path/to/libgraph-lite.so bun test
 */
import { afterEach, beforeAll, beforeEach, describe, expect, test } from 'bun:test';
import {
  mkdtempSync,
  readFileSync,
  realpathSync,
  rmSync,
  statSync,
  truncateSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { isAbsolute, join } from 'node:path';
import * as gl from '../src/index.ts';
import { Batch, Filter, Graph } from '../src/index.ts';

let graph: Graph;
beforeAll(() => {
  const library = process.env[gl.LIBRARY_ENV];
  if (!library || !isAbsolute(library) || !statSync(library).isFile()) {
    throw new Error('Set GRAPH_LITE_LIBRARY to the absolute path of the rebuilt shared library');
  }
  gl.loadLibrary(library);
  expect(gl.boundLibraryPath()).toBe(realpathSync(library));
});
beforeEach(() => {
  graph = new Graph();
});
afterEach(() => graph.close());

/** a -> b -> c ...; returns the node ids. */
function chain(g: Graph, length: number, nodeTag = 1, edgeTag = 10): bigint[] {
  const nodes = Array.from({ length }, () => g.addNode(nodeTag));
  for (let i = 1; i < nodes.length; i++) g.addEdge(at(nodes, i - 1), at(nodes, i), edgeTag);
  return nodes;
}

function at(ids: bigint[], index: number): bigint {
  const id = ids[index];
  if (id === undefined) throw new Error(`no id at ${index}`);
  return id;
}

function thrown(run: () => unknown): gl.GraphLiteError {
  try {
    run();
  } catch (error) {
    return error as gl.GraphLiteError;
  }
  throw new Error('expected a throw');
}

describe('library', () => {
  test('version matches the loaded library', () => {
    const [major, minor, patch] = gl.version();
    expect(gl.versionString()).toBe(`${major}.${minor}.${patch}`);
    gl.checkVersion(major, minor, patch);
    const error = thrown(() => gl.checkVersion(major, minor, patch + 1));
    expect(error).toBeInstanceOf(gl.VersionMismatchError);
    expect(error.status).toBe(gl.Status.versionMismatch);
    expect(gl.formatVersion()).toBeGreaterThanOrEqual(2);
    expect(gl.statusString(3)).not.toBe('');
    expect(gl.statusString(12345)).not.toBe('');
  });
});

describe('model', () => {
  test('nodes and edges', () => {
    const a = graph.addNode(7);
    const b = graph.addNode(2n ** 64n - 1n);
    const edge = graph.addEdge(a, b, 30);
    expect([graph.nodeCount, graph.edgeCount]).toEqual([2, 1]);
    expect(graph.nodeTag(b)).toBe(2n ** 64n - 1n);
    expect(graph.edgeInfo(edge)).toEqual({ source: a, target: b, tag: 30n });
    expect(graph.outEdges(a)).toEqual([edge]);
    expect(graph.inEdges(b)).toEqual([edge]);
    expect(graph.inEdges(a)).toEqual([]);
    expect([graph.outDegree(a), graph.inDegree(a)]).toEqual([1, 0]);
    expect(graph.outNeighbors(a)).toEqual([b]);
    expect(graph.inNeighbors(b)).toEqual([a]);
    expect(graph.memoryUsage()).toBeGreaterThan(0);
    graph.removeEdge(edge);
    expect(graph.edgeCount).toBe(0);
    graph.removeNode(a);
    expect(graph.nodeCount).toBe(1);
  });

  test('a missing id throws NotFoundError with its status', () => {
    const error = thrown(() => graph.nodeTag(99));
    expect(error).toBeInstanceOf(gl.NotFoundError);
    expect(error.status).toBe(3);
    expect(error.operation).toBe('graph_lite_node_tag');
    expect(error.message).toContain('status 3');
    expect(() => graph.removeNode(99)).toThrow(gl.NotFoundError);
    expect(() => graph.removeEdge(99)).toThrow(gl.NotFoundError);
    expect(() => graph.outEdges(99)).toThrow(gl.NotFoundError);
    expect(() => graph.outNeighbors(99)).toThrow(gl.NotFoundError);
    expect(() => graph.inDegree(99)).toThrow(gl.NotFoundError);
    expect(() => graph.edgeInfo(99)).toThrow(gl.NotFoundError);
  });

  test('an out-of-range integer is refused before the call', () => {
    expect(() => graph.addNode(-1)).toThrow(RangeError);
    expect(() => graph.addNode(2n ** 64n)).toThrow(RangeError);
    expect(() => graph.addNode(1.5)).toThrow(RangeError);
    expect(() => graph.addNode(2 ** 60)).toThrow(RangeError);
    expect(graph.nodeCount).toBe(0);
  });

  test('many neighbors grow the buffer', () => {
    const hub = graph.addNode(1);
    const spokes = Array.from({ length: 300 }, () => graph.addNode(2));
    const edges = spokes.map((spoke) => graph.addEdge(hub, spoke, 5));
    expect(graph.outEdges(hub)).toEqual(edges);
    expect(graph.outNeighbors(hub).sort((x, y) => Number(x - y))).toEqual(spokes);
  });
});

describe('properties', () => {
  test('each value kind round-trips', () => {
    const node = graph.addNode(1);
    const values: Record<string, gl.PropertyValue> = {
      int: -(2n ** 63n),
      double: 2.5,
      whole: 3,
      yes: true,
      no: false,
      text: 'naïve 😀',
      '': 'empty key',
    };
    for (const [key, value] of Object.entries(values)) graph.setProperty('node', node, key, value);
    for (const [key, value] of Object.entries(values)) {
      expect(graph.getProperty('node', node, key)).toBe(value);
    }
    expect(graph.propertyKind('node', node, 'yes')).toBe('bool');
    expect(graph.propertyKind('node', node, 'whole')).toBe('double');
    expect(graph.propertyKind('node', node, 'int')).toBe('int');
    expect(graph.propertyKind('node', node, 'text')).toBe('string');
  });

  test('a leading byte-order mark survives the round trip', () => {
    const node = graph.addNode(1);
    graph.setProperty('node', node, '\uFEFFkey', '\uFEFFname');
    expect(graph.getProperty('node', node, '\uFEFFkey')).toBe('\uFEFFname');
  });

  test('an unpaired surrogate is refused, not folded into U+FFFD', () => {
    const node = graph.addNode(1);
    graph.setProperty('node', node, '\uFFFD', 'replacement');
    expect(() => graph.setProperty('node', node, '\uD800', 'lone')).toThrow(/unpaired surrogate/);
    expect(() => graph.setProperty('node', node, 'k', 'a\uDC00')).toThrow(RangeError);
    expect(() => graph.getProperty('node', node, '\uD800')).toThrow(RangeError);
    expect(graph.getProperty('node', node, '\uFFFD')).toBe('replacement');
    graph.setProperty('node', node, 'pair', '\uD83D\uDE00');
    expect(graph.getProperty('node', node, 'pair')).toBe('😀');
  });

  test('edge properties overwrite and remove', () => {
    const node = graph.addNode(1);
    const edge = graph.addEdge(node, node, 3);
    graph.setProperty('edge', edge, 'weight', 1n);
    graph.setProperty('edge', edge, 'weight', 'heavy');
    expect(graph.getProperty('edge', edge, 'weight')).toBe('heavy');
    graph.removeProperty('edge', edge, 'weight');
    expect(() => graph.getProperty('edge', edge, 'weight')).toThrow(gl.NotFoundError);
  });

  test('bad values are refused at the boundary', () => {
    const node = graph.addNode(1);
    expect(() => graph.setProperty('node', node, 'k', [1] as never)).toThrow(TypeError);
    expect(() => graph.setProperty('node', node, 'k', 'a\0b')).toThrow(/NUL/);
    expect(() => graph.setProperty('node', node, 'k', 2n ** 63n)).toThrow(RangeError);
    expect(() => graph.setProperty('vertex' as never, node, 'k', 1)).toThrow(RangeError);
    expect(() => graph.getProperty('node', node, 'k')).toThrow(gl.NotFoundError);
  });
});

describe('walks', () => {
  test('cursors iterate, drain and outlive the graph', () => {
    const g = new Graph();
    const nodes = chain(g, 4);
    expect([...g.nodes()]).toEqual(nodes);
    expect([...g.edges()]).toHaveLength(3);
    expect([...g.cursor('outNeighbors', nodes[0])]).toEqual([at(nodes, 1)]);
    expect([...g.cursor('inNeighbors', nodes[1])]).toEqual([at(nodes, 0)]);
    expect([...g.cursor('outEdges', nodes[0])]).toEqual(g.outEdges(at(nodes, 0)));
    expect([...g.cursor('inEdges', nodes[1])]).toEqual(g.inEdges(at(nodes, 1)));
    let held: gl.Cursor;
    {
      using cursor = g.nodes();
      held = cursor;
      expect(cursor.next()).toEqual({ done: false, value: at(nodes, 0) });
      expect(cursor.drain()).toEqual(nodes.slice(1));
      expect(cursor.drain()).toEqual([]);
      expect(cursor.next().done).toBe(true);
    }
    expect(held.closed).toBe(true);
    const survivor = g.nodes();
    g.close();
    expect([...survivor]).toEqual(nodes);
    expect(() => graph.cursor('outEdges', 99)).toThrow(gl.NotFoundError);
  });

  test('traversal orders, limits and filters', () => {
    const root = graph.addNode(1);
    const left = graph.addNode(1);
    const right = graph.addNode(2);
    const leaf = graph.addNode(1);
    graph.addEdge(root, left, 10);
    graph.addEdge(root, right, 20);
    graph.addEdge(left, leaf, 10);
    expect([...graph.traverse(root)]).toEqual([root, left, right, leaf]);
    expect([...graph.traverse(root, { order: 'depthFirst' })].sort()).toEqual(
      [root, left, right, leaf].sort(),
    );
    expect([...graph.traverse(leaf, { direction: 'reverse' })]).toEqual([leaf, left, root]);
    expect([...graph.traverse(root, { edgeTag: 10 })]).toEqual([root, left, leaf]);
    expect([...graph.traverse(root, { nodeTag: 2 })]).toEqual([root, right]);
    const limited = graph.traverse(root, { maxDepth: 1 });
    expect([...limited]).toEqual([root, left, right]);
    expect(limited.partial).toBe(true);
    const whole = graph.traverse(root);
    expect([...whole]).toHaveLength(4);
    expect(whole.partial).toBe(false);
    expect([...graph.traverse(root, { maxResults: 2 })]).toHaveLength(2);
    using only = new Filter({ edgeTags: [10, 20], nodeTags: [1] });
    expect([...graph.traverse(root, { filter: only })]).toEqual([root, left, leaf]);
    expect(() => graph.traverse(root, { filter: only, nodeTag: 1 })).toThrow(TypeError);
    expect(() => graph.traverse(99)).toThrow(gl.NotFoundError);
    expect(() => graph.traverse(root, { order: 'sideways' as never })).toThrow(RangeError);
  });

  test('paths', () => {
    const nodes = chain(graph, 40);
    const [first, last] = [at(nodes, 0), at(nodes, 39)];
    graph.addEdge(first, last, 99);
    expect(graph.shortestPath(first, last)).toEqual([first, last]);
    expect(graph.shortestPath(first, last, { edgeTag: 10 })).toEqual(nodes);
    expect(graph.shortestPath(last, first, { direction: 'reverse', edgeTag: 10 })).toEqual(
      nodes.toReversed(),
    );
    const found = graph.anyPath(first, last);
    expect([found?.at(0), found?.at(-1)]).toEqual([first, last]);
    expect(graph.anyPath(first, last, { edgeTag: 10 })).toEqual(nodes);
    expect(graph.shortestPath(last, first)).toBeNull();
    expect(graph.anyPath(last, first)).toBeNull();
    using only = new Filter({ edgeTags: [10] });
    expect(graph.shortestPath(first, last, { filter: only })).toEqual(nodes);
    using none = new Filter({ edgeTags: [12345] });
    expect(graph.shortestPath(first, last, { filter: none })).toBeNull();
    expect(() => graph.shortestPath(first, 9999)).toThrow(gl.NotFoundError);
  });

  test('anyPath refuses a filter instead of ignoring it', () => {
    const nodes = chain(graph, 3);
    graph.addEdge(at(nodes, 0), at(nodes, 2), 99);
    using only = new Filter({ edgeTags: [10] });
    const options: gl.PathOptions = { direction: 'forward', filter: only };
    expect(() => graph.anyPath(at(nodes, 0), at(nodes, 2), options)).toThrow(/shortestPath/);
    expect(graph.shortestPath(at(nodes, 0), at(nodes, 2), options)).toEqual(nodes);
    // A getter that hides the filter on its first read cannot slip it past the check.
    let reads = 0;
    const shifty = {
      get filter() {
        reads += 1;
        return reads === 1 ? undefined : only;
      },
    };
    const first = graph.anyPath(at(nodes, 0), at(nodes, 2), shifty as never);
    expect(reads).toBe(1);
    expect(first).toEqual([at(nodes, 0), at(nodes, 2)]);
  });
});

describe('snapshots and batches', () => {
  test('a snapshot stays frozen, read-only and outlives its source', () => {
    const source = new Graph();
    const node = source.addNode(1);
    source.setProperty('node', node, 'name', 'before');
    using frozen = source.snapshot();
    source.addNode(2);
    source.setProperty('node', node, 'name', 'after');
    expect([source.nodeCount, frozen.nodeCount]).toEqual([2, 1]);
    const error = thrown(() => frozen.addNode(3));
    expect(error).toBeInstanceOf(gl.ReadOnlyError);
    expect(error.status).toBe(gl.Status.readOnly);
    source.close();
    expect(frozen.getProperty('node', node, 'name')).toBe('before');
    expect([...frozen.traverse(node)]).toEqual([node]);
  });

  test('a batch applies all or nothing', () => {
    const first = graph.reserveNodeIds(2);
    const second = first + 1n;
    const edge = graph.reserveEdgeIds(1);
    {
      using batch = new Batch();
      batch.addNode(first, 1).addNode(second, 2).addEdge(edge, first, second, 9);
      batch.setProperty('node', first, 'n', 5n).setProperty('edge', edge, 'w', 0.5);
      batch.setProperty('node', second, 'ok', true).setProperty('node', second, 's', 'text');
      expect(batch.size).toBe(7);
      graph.apply(batch);
    }
    expect([graph.nodeCount, graph.edgeCount]).toEqual([2, 1]);
    expect(graph.getProperty('node', first, 'n')).toBe(5n);
    expect(graph.getProperty('edge', edge, 'w')).toBe(0.5);
    expect(graph.getProperty('node', second, 'ok')).toBe(true);
    expect(graph.getProperty('node', second, 's')).toBe('text');

    using refused = new Batch();
    refused.removeEdge(edge).removeNode(first).removeNode(9999);
    const error = thrown(() => graph.apply(refused));
    expect(error).toBeInstanceOf(gl.NotFoundError);
    expect(error.batchIndex).toBe(2n);
    expect(error.message).toContain('batch operation 2');
    expect([graph.nodeCount, graph.edgeCount]).toEqual([2, 1]);

    using removal = new Batch();
    graph.apply(removal.removeEdge(edge).removeNode(first));
    expect([graph.nodeCount, graph.edgeCount]).toEqual([1, 0]);
  });

  test('compaction keeps every answer', () => {
    const nodes = chain(graph, 20);
    graph.removeNode(at(nodes, 0));
    expect(graph.compactionDebt()).toBeGreaterThanOrEqual(0);
    graph.compact();
    graph.addNode(1);
    expect(graph.nodeCount).toBe(20);
    expect([...graph.traverse(at(nodes, 1))]).toEqual(nodes.slice(1));
    using frozen = graph.snapshot();
    expect(() => frozen.compact()).toThrow(gl.ReadOnlyError);
  });
});

describe('persistence', () => {
  let directory: string;
  beforeEach(() => {
    directory = mkdtempSync(join(tmpdir(), 'graph-lite-js-'));
  });
  afterEach(() => rmSync(directory, { recursive: true, force: true }));

  test('save and load round-trip, and a damaged file is refused with an offset', () => {
    const path = join(directory, 'saved.bin');
    const nodes = chain(graph, 5);
    graph.setProperty('node', at(nodes, 0), 'label', 'alpha');
    expect(Number(graph.save(path))).toBe(statSync(path).size);
    {
      using loaded = Graph.load(path);
      expect([loaded.nodeCount, loaded.edgeCount]).toEqual([5, 4]);
      expect(loaded.getProperty('node', at(nodes, 0), 'label')).toBe('alpha');
      expect([...loaded.traverse(at(nodes, 0))]).toEqual(nodes);
      expect([...loaded.traverse(at(nodes, 4), { direction: 'reverse' })]).toEqual(
        nodes.toReversed(),
      );
      const savedAgain = join(directory, 'saved-again.bin');
      loaded.save(savedAgain);
      expect(readFileSync(savedAgain)).toEqual(readFileSync(path));
      expect(loaded.addNode(1)).toBe(at(nodes, 4) + 1n);
    }

    // Change the second neighbor to another in-range node. Recompute
    // the v2 checksums so the failure comes from adjacency, not integrity.
    expect(gl.formatVersion()).toBe(2);
    const assertCorrupt = (file: string, offset: number) => {
      const error = thrown(() => Graph.load(file));
      expect(error).toBeInstanceOf(gl.CorruptError);
      expect(error.status).toBe(gl.Status.corrupt);
      expect(error.operation).toBe('graph_lite_load');
      expect(error.offset).toBe(BigInt(offset));
    };
    for (const [kind, original] of [
      [8, 2], // outgoing neighbor
      [11, 1], // incoming neighbor
    ] as const) {
      const image = readFileSync(path);
      const table = 64;
      const rowBytes = 64;
      const rowCount = image.readUInt32LE(12);
      const blockRow = table + (rowCount - 1) * rowBytes;
      const blockBytes = 64 * 1024;
      let blockIndex = 0;
      let neighborOffset = 0;
      for (let row = table; row < blockRow; row += rowBytes) {
        const length = Number(image.readBigUInt64LE(row + 16));
        if (image.readUInt32LE(row) === kind) {
          const start = Number(image.readBigUInt64LE(row + 8));
          expect(length).toBe(16);
          neighborOffset = start + 4;
          expect(image.readUInt32LE(neighborOffset)).toBe(original);
          image.writeUInt32LE(0, neighborOffset);
          const hash = Bun.hash.xxHash3(image.subarray(start, start + length));
          image.writeBigUInt64LE(hash, row + 40);
          const blocks = Number(image.readBigUInt64LE(blockRow + 8));
          const blocksLength = Number(image.readBigUInt64LE(blockRow + 16));
          image.writeBigUInt64LE(hash, blocks + 8 * blockIndex);
          image.writeBigUInt64LE(
            Bun.hash.xxHash3(image.subarray(blocks, blocks + blocksLength)),
            blockRow + 40,
          );
          break;
        }
        blockIndex += Math.ceil(length / blockBytes);
      }
      expect(neighborOffset).toBeGreaterThan(table);
      image.writeBigUInt64LE(Bun.hash.xxHash3(image.subarray(table, blockRow + rowBytes)), 48);
      image.writeBigUInt64LE(Bun.hash.xxHash3(image.subarray(0, 56)), 56);
      const damaged = join(directory, `damaged-${kind}.bin`);
      writeFileSync(damaged, image);
      assertCorrupt(damaged, neighborOffset);
    }
    const truncated = Math.floor(statSync(path).size / 2);
    truncateSync(path, truncated);
    assertCorrupt(path, truncated);
    expect(() => Graph.load(join(directory, 'absent.bin'))).toThrow(gl.IoError);
  });
});

describe('algorithms', () => {
  test('an empty graph has empty results', () => {
    expect(graph.pagerank().size).toBe(0);
    expect(graph.stronglyConnectedComponents()).toEqual({ labels: new Map(), count: 0 });
    expect(graph.kHopCount([])).toEqual([]);
  });

  test('pagerank', () => {
    const hub = graph.addNode(1);
    const spokes = Array.from({ length: 4 }, () => graph.addNode(1));
    for (const spoke of spokes) graph.addEdge(spoke, hub, 1);
    const scores = graph.pagerank();
    expect([...scores.values()].reduce((sum, score) => sum + score, 0)).toBeCloseTo(1, 4);
    expect([...scores].sort((x, y) => y[1] - x[1])[0]?.[0]).toBe(hub);
    const seeded = graph.pagerank({ seeds: [at(spokes, 0)], maxIterations: 50, tolerance: 0 });
    expect(seeded.get(at(spokes, 0)) ?? 0).toBeGreaterThan(seeded.get(at(spokes, 1)) ?? 1);
    expect(() => graph.pagerank({ seeds: [9999] })).toThrow(gl.NotFoundError);
    expect(() => graph.pagerank({ damping: 1.5 })).toThrow(gl.InvalidArgumentError);
  });

  test('components and communities', () => {
    const [a, b, c] = chain(graph, 3) as [bigint, bigint, bigint];
    graph.addEdge(c, a, 10);
    const lone = graph.addNode(2);
    const d = graph.addNode(1);
    graph.addEdge(c, d, 10);
    const strong = graph.stronglyConnectedComponents();
    expect(strong.count).toBe(3);
    expect(strong.labels).toEqual(
      new Map([
        [a, a],
        [b, a],
        [c, a],
        [lone, lone],
        [d, d],
      ]),
    );
    const weak = graph.weaklyConnectedComponents();
    expect(weak.count).toBe(2);
    expect(weak.labels.get(d)).toBe(a);
    const communities = graph.labelPropagation({ maxIterations: 20 });
    expect([...communities.labels.keys()]).toEqual([a, b, c, lone, d]);
    expect(communities.count).toBe(new Set(communities.labels.values()).size);
    using only = new Filter({ nodeTags: [2] });
    expect(graph.weaklyConnectedComponents(only)).toEqual({
      labels: new Map([[lone, lone]]),
      count: 1,
    });
  });

  test('k-hop count', () => {
    const nodes = chain(graph, 6);
    expect(graph.kHopCount([at(nodes, 0), at(nodes, 4)], { maxHops: 2 })).toEqual([2, 1]);
    expect(graph.kHopCount([at(nodes, 0)])).toEqual([5]);
    expect(graph.kHopCount([at(nodes, 5)], { direction: 'reverse' })).toEqual([5]);
    expect(() => graph.kHopCount([9999])).toThrow(gl.NotFoundError);
  });
});
