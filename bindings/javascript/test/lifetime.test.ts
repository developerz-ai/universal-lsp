/**
 * Handle lifetime and library loading, observed at the native boundary.
 *   GRAPH_LITE_LIBRARY=/path/to/libgraph-lite.so bun test
 */
import { describe, expect, test } from 'bun:test';
import { copyFileSync, mkdtempSync, realpathSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { lib } from '../src/abi.ts';
import * as gl from '../src/index.ts';
import { Filter, Graph } from '../src/index.ts';

type Native = (...args: unknown[]) => unknown;

/** Records every call of one bound entry point while `run` runs; the real one still runs. */
function spied<T>(name: string, run: (calls: unknown[][]) => T): T {
  const table = lib() as unknown as Record<string, Native>;
  const original = table[name] as Native;
  const calls: unknown[][] = [];
  table[name] = (...args) => {
    calls.push(args);
    return original(...args);
  };
  const restore = () => {
    table[name] = original;
  };
  let result: T;
  try {
    result = run(calls);
  } catch (error) {
    restore();
    throw error;
  }
  if (result instanceof Promise) return result.finally(restore) as T;
  restore();
  return result;
}

describe('lifetime', () => {
  test('a closed handle refuses use and is released exactly once', () => {
    const g = new Graph();
    const pointer = g.pointer;
    spied('graph_lite_graph_destroy', (released) => {
      g.close();
      g.close();
      expect(released).toEqual([[pointer]]);
    });
    expect(g.closed).toBe(true);
    expect(() => g.addNode(1)).toThrow(gl.ClosedError);
    expect(() => g.nodeCount).toThrow(gl.ClosedError);
  });

  test('abandoned handles are released by the collector', async () => {
    await spied('graph_lite_graph_destroy', async (released) => {
      const created = new Set<unknown>();
      (() => {
        for (let i = 0; i < 500; i++) created.add(new Graph().pointer);
      })();
      const collected = () => released.filter(([pointer]) => created.has(pointer)).length;
      // Finalization callbacks run on a later turn of the event loop, when the
      // collector decides; wait for that event, bounded.
      for (let turn = 0; turn < 200 && collected() === 0; turn++) {
        Bun.gc(true);
        await new Promise((resolve) => setTimeout(resolve, 5));
      }
      expect(collected()).toBeGreaterThan(0);
    });
  });

  test('a pointer cannot be adopted from outside', () => {
    using g = new Graph();
    const Adopting = Graph as unknown as new (...args: unknown[]) => Graph;
    spied('graph_lite_graph_destroy', (released) => {
      expect(() => new Adopting(g.pointer)).toThrow(/takes no arguments/);
      expect(() => new Adopting(Symbol('adopt'), g.pointer)).toThrow(TypeError);
      expect(released).toEqual([]);
    });
    expect(g.addNode(1)).toBe(1n);
  });

  test('an options getter that closes the graph cannot leave a freed pointer in the call', () => {
    const closing = (g: Graph) =>
      ({
        get direction() {
          g.close();
          return 'forward' as const;
        },
      }) as const;
    const closingIds = (g: Graph, id: bigint) => ({
      *[Symbol.iterator]() {
        g.close();
        yield id;
      },
    });
    const cases: Array<[string, (g: Graph, node: bigint) => unknown]> = [
      ['graph_lite_traversal_open', (g, node) => g.traverse(node, closing(g))],
      ['graph_lite_any_path', (g, node) => g.anyPath(node, node, closing(g))],
      ['graph_lite_shortest_path', (g, node) => g.shortestPath(node, node, closing(g))],
      ['graph_lite_k_hop_count', (g, node) => g.kHopCount([node], closing(g))],
      ['graph_lite_k_hop_count', (g, node) => g.kHopCount(closingIds(g, node))],
      ['graph_lite_pagerank', (g, node) => g.pagerank({ seeds: closingIds(g, node) })],
      [
        'graph_lite_label_propagation',
        (g) =>
          g.labelPropagation({
            get maxIterations() {
              g.close();
              return 5;
            },
          }),
      ],
    ];
    for (const [name, run] of cases) {
      const g = new Graph();
      const node = g.addNode(1);
      spied(name, (calls) => {
        expect(() => run(g, node)).toThrow(gl.ClosedError);
        expect(calls).toEqual([]);
      });
    }
  });

  test('a value that would run caller code during marshalling is refused by type', () => {
    using g = new Graph();
    const sneaky = {
      valueOf() {
        g.close();
        return 1n;
      },
    };
    expect(() => g.addNode(sneaky as never)).toThrow(TypeError);
    expect(g.closed).toBe(false);
  });
});

describe('result buffers', () => {
  test('are sized for the admitted nodes, by the size query', () => {
    using g = new Graph();
    for (let i = 0; i < 50; i++) g.addNode(1);
    const lone = g.addNode(2);
    using only = new Filter({ nodeTags: [2] });
    spied('graph_lite_wcc', (calls) => {
      expect(g.weaklyConnectedComponents(only)).toEqual({
        labels: new Map([[lone, lone]]),
        count: 1,
      });
      expect(calls.map((args) => args[4])).toEqual([0n, 1n]);
    });
    spied('graph_lite_pagerank', (calls) => {
      expect([...g.pagerank({ filter: only }).keys()]).toEqual([lone]);
      expect(calls.map((args) => args[9])).toEqual([0n, 1n]);
    });
  });
});

describe('library loading', () => {
  test('the bound library cannot be replaced', () => {
    using g = new Graph();
    const bound = gl.boundLibraryPath() as string;
    expect(gl.loadLibrary(bound)).toBe(lib());
    const directory = mkdtempSync(join(tmpdir(), 'graph-lite-js-'));
    try {
      const other = join(directory, 'libgraph-lite-other.so');
      copyFileSync(bound, other);
      let message = '';
      try {
        gl.loadLibrary(other);
      } catch (error) {
        expect(error).toBeInstanceOf(gl.LibraryLoadError);
        message = (error as Error).message;
      }
      expect(message).toContain(bound);
      expect(message).toContain(realpathSync(other));
      expect(g.addNode(1)).toBe(1n);
    } finally {
      rmSync(directory, { recursive: true, force: true });
    }
  });

  test('a default-named library in the working directory is not loaded', () => {
    const bound = gl.boundLibraryPath() as string;
    const name = process.platform === 'darwin' ? 'libgraph-lite.dylib' : 'libgraph-lite.so';
    const directory = realpathSync(mkdtempSync(join(tmpdir(), 'graph-lite-js-')));
    try {
      const planted = join(directory, name);
      copyFileSync(bound, planted);
      const index = JSON.stringify(join(import.meta.dir, '../src/index.ts'));
      const run = (script: string) => {
        const { GRAPH_LITE_LIBRARY: _unset, ...env } = process.env;
        const result = Bun.spawnSync([process.execPath, '-e', script], { cwd: directory, env });
        return result.stdout.toString() + result.stderr.toString();
      };
      const implicit = run(`
        import * as gl from ${index};
        try { gl.version(); } catch (error) { console.log('refused', (error as Error).name); }
        console.log('bound', gl.boundLibraryPath());
      `);
      expect(implicit).toContain('bound');
      expect(implicit).not.toContain(planted);
      // The same file IS loaded when it is named explicitly.
      const explicit = run(`
        import * as gl from ${index};
        gl.loadLibrary(${JSON.stringify(name)});
        console.log('bound', gl.boundLibraryPath());
      `);
      expect(explicit).toContain(`bound ${planted}`);
    } finally {
      rmSync(directory, { recursive: true, force: true });
    }
  });

  test('a missing library names the fix', () => {
    const script = `
      import { loadLibrary, LibraryLoadError } from ${JSON.stringify(join(import.meta.dir, '../src/index.ts'))};
      try { loadLibrary('/nonexistent/libgraph-lite.so'); }
      catch (error) { if (error instanceof LibraryLoadError) console.log(error.message); }
    `;
    const result = Bun.spawnSync([process.execPath, '-e', script]);
    const output = result.stdout.toString();
    expect(result.exitCode).toBe(0);
    expect(output).toContain('/nonexistent/libgraph-lite.so');
    expect(output).toContain('GRAPH_LITE_LIBRARY');
  });
});
