import { describe, expect, it } from 'bun:test';

import { exploreProblems, exploreShape } from './explore-format.ts';
import {
  argsFor,
  badArgsFor,
  errorCode,
  type Obj,
  refused,
  responseProblems,
  textOf,
  toolResultProblems,
  toolsListProblems,
} from './shapes.ts';

describe('JSON-RPC response shape', () => {
  it('accepts result or error, never both or neither', () => {
    expect(responseProblems({ jsonrpc: '2.0', id: 1, result: {} }, 1)).toEqual([]);
    expect(
      responseProblems({ jsonrpc: '2.0', id: 1, error: { code: -32600, message: 'x' } }, 1),
    ).toEqual([]);
    expect(responseProblems({ jsonrpc: '2.0', id: 1 }, 1)).toEqual([
      'must carry exactly one of result / error',
    ]);
    expect(responseProblems({ jsonrpc: '2.0', id: 1, result: {}, error: {} }, 1)).toHaveLength(2);
  });
  it('checks the version, the id echo and the error shape', () => {
    const p = responseProblems({ jsonrpc: '1.0', id: 2, error: { code: 'x' } }, 1);
    expect(p.join('\n')).toContain('not "2.0"');
    expect(p.join('\n')).toContain('does not echo');
    expect(p.join('\n')).toContain('{code: integer');
    expect(responseProblems('nope', 1)).toEqual(['response is not a JSON object']);
    expect(errorCode({ error: { code: -32602 } })).toBe(-32602);
    expect(errorCode({ result: {} })).toBeNull();
  });
});

describe('MCP tool shapes', () => {
  const tool = (o: Obj): Obj => ({
    name: 'search',
    description: 'd',
    inputSchema: { type: 'object' },
    annotations: { readOnlyHint: true, openWorldHint: false },
    ...o,
  });
  it('validates tools/list entries', () => {
    expect(toolsListProblems({ tools: [tool({})] })).toEqual([]);
    expect(toolsListProblems(null)).toEqual(['tools/list result has no tools array']);
    const bad = toolsListProblems({
      tools: [tool({ name: 'bad name' }), tool({ name: 'bad name' }), tool({ inputSchema: {} })],
    }).join('\n');
    expect(bad).toContain('breaks');
    expect(bad).toContain('duplicate');
    expect(bad).toContain('inputSchema.type');
    expect(
      toolsListProblems({ tools: [tool({ annotations: { readOnlyHint: true } })] })[0],
    ).toContain('openWorldHint');
  });
  it('validates tool results: text content and boolean isError', () => {
    expect(toolResultProblems({ content: [{ type: 'text', text: 'a' }], isError: false })).toEqual(
      [],
    );
    expect(toolResultProblems({ content: [], isError: false })).toEqual([
      'content must be a non-empty array',
    ]);
    expect(toolResultProblems({ content: [{ type: 'json', json: {} }] })).toHaveLength(2);
    expect(
      textOf({
        content: [
          { type: 'text', text: 'a' },
          { type: 'text', text: 'b' },
        ],
      }),
    ).toBe('a\nb');
  });
});

describe('schema-driven arguments', () => {
  const ctx = { symbols: ['Session', 'run'], files: ['src/a.ts'] };
  const schema: Obj = {
    type: 'object',
    properties: {
      query: { type: 'string' },
      path: { type: 'string' },
      depth: { type: 'integer', minimum: 1 },
      kinds: { type: 'array', items: { type: 'string', enum: ['calls', 'imports'] } },
      verbose: { type: 'boolean' },
    },
    required: ['query', 'path', 'depth', 'kinds'],
    additionalProperties: false,
  };
  it('fills required properties with workspace values', () => {
    expect(argsFor(schema, ctx)).toEqual({
      query: 'Session',
      path: 'src/a.ts',
      depth: 2,
      kinds: ['calls'],
    });
    expect(argsFor({ type: 'object' }, ctx)).toEqual({});
  });
  it('derives refusals: not an object, each missing required, wrong type, unknown key', () => {
    const labels = badArgsFor(schema, ctx).map((b) => b.label);
    expect(labels).toEqual([
      'arguments not an object',
      'missing required "query"',
      'missing required "path"',
      'missing required "depth"',
      'missing required "kinds"',
      '"query" of the wrong type',
      'unknown property',
    ]);
    const wrong = badArgsFor(schema, ctx).find((b) => b.label.includes('wrong type'));
    expect(wrong?.args).toMatchObject({ query: 42 });
  });
  it('counts isError and -32602 as refusals, success as acceptance', () => {
    expect(refused({ error: { code: -32602, message: '' } })).toBe(true);
    expect(refused({ result: { isError: true } })).toBe(true);
    expect(refused({ result: { isError: false } })).toBe(false);
    expect(refused({ error: { code: -32603, message: '' } })).toBe(false);
  });
});

describe("dz's explore regexes", () => {
  const good = [
    '## Blast radius',
    '- `Session` (engine/src/cli/session.hpp:44) — 2 callers in `engine/src/cli/cli.cpp`, `a.cpp` +3 more; tests: `t.cpp`',
    '- `leaf` (a.cpp:3) — 0 callers',
    '',
    '**`engine/src/cli/session.hpp`** — class Session',
    '',
    '```cpp',
    '44\tclass Session {',
    '45\t  int x;',
    '... (gap) ...',
    '90\t};',
    '```',
  ].join('\n');
  it('extracts what dz extracts', () => {
    expect(exploreShape(good)).toEqual({
      definitions: 2,
      callerPaths: 2,
      blocks: 1,
      numberedLines: 3,
      strayFenceLines: 0,
    });
    expect(exploreProblems(good)).toEqual([]);
  });
  it('names each way an answer stops being parseable', () => {
    expect(exploreProblems('just prose')).toEqual([
      'no blast-radius line matches DEFINITION_RE',
      'no **`path`** header followed by a numbered fence',
    ]);
    const spaces = good.replace('44\tclass', '44  class');
    expect(exploreProblems(spaces)).toEqual(['1 fence lines are not NNN<TAB>text or a gap']);
    // A path with a colon or a space no longer matches DEFINITION_RE: dz would drop it.
    expect(exploreShape('- `x` (C:/a b.ts:3)').definitions).toBe(0);
  });
});

describe('a server that dies', () => {
  it('answers every request in flight, and every later one, with nothing at once', async () => {
    const { McpClient } = await import('./client.ts');
    // Reads both requests, then exits: two are in flight when it dies.
    await using c = new McpClient(['sh', '-c', 'read -r _; read -r _'], '/', {});
    const started = performance.now();
    const lost = await Promise.all([
      c.request('ping', undefined, 30_000),
      c.request('ping', undefined, 30_000),
    ]);
    expect(lost.map((r) => r.msg)).toEqual([null, null]);
    expect(c.open).toBe(false);
    expect((await c.request('ping', undefined, 30_000)).msg).toBeNull();
    expect(performance.now() - started).toBeLessThan(10_000);
  });
});

describe('closing a session', () => {
  it('gives up after the time it was told on a server that does not exit', async () => {
    const { McpClient } = await import('./client.ts');
    // Then one that does, and leaves its output to a child.
    for (const server of ['exec sleep 60', 'sleep 60 & read -r _']) {
      await using c = new McpClient(['sh', '-c', server], '/', {});
      const started = performance.now();
      expect(await c.closeAndTimeExit(200)).toEqual({ ms: null, code: null });
      expect(performance.now() - started).toBeLessThan(3_000);
    }
  });

  it('keeps nobody waiting who is done: a script ends with its last session', async () => {
    const script =
      `const { McpClient } = await import(${JSON.stringify(`${import.meta.dir}/client.ts`)});` +
      "const c = new McpClient(['cat'], '/', {}); console.log((await c.closeAndTimeExit(60_000)).code);";
    const proc = Bun.spawn([process.execPath, '-e', script], { stdout: 'pipe', timeout: 10_000 });
    expect(await new Response(proc.stdout).text()).toBe('0\n');
    expect(await proc.exited).toBe(0);
  });
});
