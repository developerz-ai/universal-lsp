import { describe, expect, it } from 'bun:test';
import { chmodSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { pssOf } from '../../bench/apart.ts';
import { nothing, questionAt, saidElsewhere, summaryOf } from '../../bench/early_answers_bench.ts';
import { pickNames, question, unfinished } from '../../bench/open_projects_bench.ts';
import { definedOnce } from '../../bench/questions.ts';
import { lines, Session } from '../../bench/session.ts';
import { scratchDir } from '../lib/scratch.ts';

const GO = new Map([
  ['a.go', 'func cleanPath(p string) {}\nfunc z() { cleanPath("x"); addRoute(1) }'],
  ['b.go', 'func addRoute(i int) {}\nfunc y() { cleanPath(p) } // addRoute(2)'],
  ['c.go', 'func twice() {}\nfunc x() { addRoute(3) }'],
  ['d.go', 'func twice() {}\nfunc w() { cleanPath(q) }'],
]);

describe('the names a bench asks about', () => {
  it('are defined once, with the files that call them and not the one that only defines them', () => {
    const once = definedOnce(GO);
    expect([...once.keys()]).toEqual(['addRoute', 'cleanPath', 'w', 'x', 'y', 'z']);
    expect([...(once.get('addRoute') ?? [])]).toEqual(['a.go', 'c.go']);
    expect([...(once.get('cleanPath') ?? [])]).toEqual(['a.go', 'b.go', 'd.go']);
  });
  it('are of more than one word, called from two files, and spread over the alphabet', () => {
    expect(pickNames(GO)).toEqual(['addRoute', 'cleanPath']);
    expect(pickNames(GO, 1)).toEqual(['addRoute']);
    expect(pickNames(new Map())).toEqual([]);
  });
});

describe('the memory bench', () => {
  it('reads what a process holds with shared pages split, not the parts of it', () => {
    const rollup =
      'Rss:  900 kB\nPss:                 412 kB\nPss_Anon:  300 kB\nPss_File:  112 kB\n';
    expect(pssOf(rollup)).toBe(412 * 1024);
    expect(() => pssOf('Rss: 900 kB\n')).toThrow('without a Pss line');
  });
  it('asks both the same question', () => {
    expect(question('codegraph', 'callers', 'f')).toEqual(['codegraph_callers', { symbol: 'f' }]);
    expect(question('ulsp', 'callers', 'f')[0]).toBe('relations');
    expect(question('ulsp', 'search', 'f')).toEqual(['search', { query: 'f' }]);
    expect(question('codegraph', 'search', 'f')).toEqual(['codegraph_search', { query: 'f' }]);
  });
  it('waits for an answer that is still being completed', () => {
    expect(unfinished('status: partial\nsummary: 1 match')).toBe(true);
    expect(unfinished('status: ok\nsummary: 1 match for "partial"')).toBe(false);
  });
});

describe('the early answers bench', () => {
  it('asks every name once before a name comes again, with another kind', () => {
    const names = ['a', 'b', 'c', 'd', 'e'];
    const all = Array.from({ length: 20 }, (_, i) => questionAt(names, i));
    expect(all.slice(0, 5).map((q) => q.name)).toEqual(names);
    expect(new Set(all.map((q) => `${q.kind} ${q.name}`)).size).toBe(20);
    expect(() => questionAt(names, 20)).toThrow('no question is left');
  });
  it('asks no question twice when the names divide by the kinds', () => {
    const names = ['a', 'b', 'c', 'd'];
    const all = Array.from({ length: 16 }, (_, i) => questionAt(names, i));
    expect(new Set(all.map((q) => `${q.kind} ${q.name}`)).size).toBe(16);
  });
  it('takes a whole answer, and no refusal or half answer', () => {
    expect(summaryOf('status: ok\nsummary: 1 symbol named "f"\n')).toBe('1 symbol named "f"');
    expect(summaryOf('status: refused\nsummary: 2 symbols named "f"\n')).toBeUndefined();
    expect(summaryOf('status: partial\nsummary: 0 callers\n')).toBeUndefined();
  });
  it('knows an answer that found nothing', () => {
    for (const empty of [
      '0 callers proven within 1 hop',
      '0 matches for "f"',
      '1 changed → 0 dependents in 1 files; tests: unknown',
    ])
      expect(nothing(empty)).toBe(true);
    for (const found of [
      '10 callers within 1 hop (10 certain, 0 uncertain)',
      '1 callers within 1 hop (0 certain, 1 uncertain)',
      '1 changed → 20 dependents in 4 files',
    ])
      expect(nothing(found)).toBe(false);
  });
  it('finds a name elsewhere in the code, not in comments', () => {
    expect(saidElsewhere(GO, 'addRoute')).toBe(2);
    expect(saidElsewhere(GO, 'w')).toBe(0);
  });
});

describe('a session', () => {
  it('puts lines back together that arrive in pieces', () => {
    const got: string[] = [];
    const take = lines((line) => got.push(line));
    for (const piece of ['{"a"', ':1}\n{"b":2}\n\n{"c', '":3}\n{"d"']) take(piece);
    expect(got).toEqual(['{"a":1}', '{"b":2}', '{"c":3}']);
  });

  // The server is a script with a shebang, which Windows cannot start.
  const posix = it.skipIf(process.platform === 'win32');
  const serve = (dir: string, body: string) => {
    const bin = join(dir, 'server');
    writeFileSync(
      bin,
      `#!${process.execPath}
const say = (m) => console.log(JSON.stringify({ jsonrpc: '2.0', ...m }));
for await (const line of console) { const m = JSON.parse(line); ${body} }
`,
    );
    chmodSync(bin, 0o755);
    return bin;
  };
  const env = { PATH: process.env['PATH'] ?? '' };
  posix('answers what the server asks, and gives the text or the error of a tool', async () => {
    using scratch = scratchDir('session-');
    const bin = serve(
      scratch.dir,
      `if (m.method === 'initialize') say({ id: m.id, result: {} });
       if (m.method === 'tools/call') { globalThis.asked = m; say({ id: 1, method: 'roots/list' }); }
       if (m.result?.roots) say({ id: asked.id, result: {
         content: [{ type: 'text', text: m.result.roots[0].uri }],
         isError: asked.params.name === 'bad' } });`,
    );
    const session = await Session.open(bin, scratch.dir, env);
    expect((await session.call('good', {})).text).toBe(`file://${scratch.dir}`);
    await expect(session.call('bad', { a: 1 })).rejects.toThrow('bad {"a":1}: file://');
  });
  posix('fails when the server ends instead of answering', async () => {
    using scratch = scratchDir('session-');
    const bin = serve(scratch.dir, `console.error('no index here'); process.exit(3);`);
    await expect(Session.open(bin, scratch.dir, env)).rejects.toThrow(/ended \(3\).*no index/s);
  });
});
