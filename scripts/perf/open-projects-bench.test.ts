import { describe, expect, it } from 'bun:test';
import { chmodSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { cpuOf, cpuOfRunning, pssOf, startRun } from '../../bench/apart.ts';
import {
  nothing,
  questionsFor,
  saidElsewhere,
  summaryOf,
} from '../../bench/early_answers_bench.ts';
import {
  answeredByBoth,
  answers,
  askAtOnce,
  pickNames,
  question,
  unfinished,
} from '../../bench/open_projects_bench.ts';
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
  it('reads the processor time of a process, whatever its name is, with that of its children', () => {
    const rest = '1 1 1 0 -1 4194304 100 0 0 0 7 3 20 10 20 0 1 0 100 1000 10';
    expect(cpuOf(`42 (node) S ${rest}`)).toBe(400);
    expect(cpuOf(`42 (a) b (c) S ${rest}`)).toBe(400);
    expect(() => cpuOf('42 (node) S 1')).toThrow('without its times');
  });
  it.skipIf(process.platform !== 'linux')(
    'adds up what one run has running, and no other',
    async () => {
      using run = startRun();
      using other = startRun();
      const busy = 'i=0; while [ $i -lt 200000 ]; do i=$((i+1)); done; echo; read _';
      const child = Bun.spawn(['sh', '-c', busy], {
        ...{ env: { BENCH_RUN: run.mark }, stdin: 'pipe', stdout: 'pipe' },
      });
      let used = 0;
      const until = performance.now() + 20_000;
      while (used === 0 && child.exitCode === null && performance.now() < until) {
        await Bun.sleep(5);
        used = cpuOfRunning(run.mark);
      }
      expect(used).toBeGreaterThan(0);
      expect(cpuOfRunning(other.mark)).toBe(0);
    },
    30_000,
  );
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

describe('the times once everything is indexed', () => {
  it('take no reply for an answer that asks back or does not know the name', () => {
    expect(answers('ulsp', 'status: ok\nsummary: 0 callers proven')).toBe(true);
    expect(answers('ulsp', 'status: refused\nsummary: "f" names 2 symbols')).toBe(false);
    expect(answers('ulsp', 'status: partial\nsummary: 1 caller')).toBe(false);
    expect(answers('codegraph', 'No callers found for "f"')).toBe(true);
    expect(answers('codegraph', 'Symbol "f" not found in the codebase')).toBe(false);
  });
  it('drop a question for both tools when one did not answer it, that kind of it only', () => {
    const at = (arm: string, kind: 'search' | 'callers', name: string, answered: boolean) => ({
      ...{ arm, repo: 'gin', kind, name, answered },
    });
    const kept = [at('ulsp', 'search', 'f', true), at('codegraph', 'callers', 'g', true)];
    const dropped = [at('ulsp', 'callers', 'f', false), at('codegraph', 'callers', 'f', true)];
    expect(answeredByBoth([...kept, ...dropped])).toEqual(kept);
  });
  it('have all agents ask at once, each its own in turn, and no reply that is no answer', async () => {
    const heard: string[] = [];
    const agent = (name: string, refused = '') => ({
      session: {
        call: async (_tool: string, args: object) => {
          heard.push(`${name} ${Object.values(args)[0]}`);
          await Bun.sleep(1);
          const text = Object.values(args)[0] === refused ? 'status: refused\n' : 'status: ok\n';
          return { text, ms: 1 };
        },
      },
      asked: ['f', 'g'].map((asked) => ({ kind: 'callers' as const, name: asked })),
    });
    await askAtOnce('ulsp', [agent('a'), agent('b')]);
    expect(heard).toEqual(['a f', 'b f', 'a g', 'b g']);
    await expect(askAtOnce('ulsp', [agent('a'), agent('b', 'g')])).rejects.toThrow('callers g');
  });
});

describe('the early answers bench', () => {
  it.each([1, 3, 4, 5])('asks every question once, of %i names, all names first', (count) => {
    const names = ['a', 'b', 'c', 'd', 'e'].slice(0, count);
    const all = [...questionsFor(names)];
    expect(all.slice(0, count).map((q) => q.name)).toEqual(names);
    expect(all).toHaveLength(4 * count);
    expect(new Set(all.map((q) => `${q.kind} ${q.name}`)).size).toBe(4 * count);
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
    expect([...saidElsewhere(GO, ['addRoute', 'w'])]).toEqual([
      ['addRoute', 2],
      ['w', 0],
    ]);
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
  const serve = (dir: string, body: string, first = '') => {
    const bin = join(dir, 'server');
    writeFileSync(
      bin,
      `#!${process.execPath}
${first}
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
    await using session = await Session.open(bin, scratch.dir, env);
    expect((await session.call('good', {})).text).toBe(`file://${scratch.dir}`);
    await expect(session.call('bad', { a: 1 })).rejects.toThrow('bad {"a":1}: file://');
  });
  posix('ends the server when its scope ends, and one that will not open', async () => {
    using scratch = scratchDir('session-');
    const pid = join(scratch.dir, 'pid');
    const body = `if (m.method === 'initialize')
      say({ id: m.id, ...(process.env['REFUSE'] ? { error: { message: 'no' } } : { result: {} }) });`;
    const bin = serve(
      scratch.dir,
      body,
      `require('fs').writeFileSync('${pid}', '' + process.pid);`,
    );
    const alive = () => {
      try {
        return process.kill(Number(readFileSync(pid, 'utf8')), 0);
      } catch {
        return false;
      }
    };
    {
      await using session = await Session.open(bin, scratch.dir, env);
      expect(session).toBeDefined();
      expect(alive()).toBe(true);
    }
    expect(alive()).toBe(false);
    await expect(Session.open(bin, scratch.dir, { ...env, REFUSE: '1' })).rejects.toThrow('no');
    expect(alive()).toBe(false);
  });
  posix('fails when the server ends instead of answering', async () => {
    using scratch = scratchDir('session-');
    const bin = serve(scratch.dir, `console.error('no index here'); process.exit(3);`);
    await expect(Session.open(bin, scratch.dir, env)).rejects.toThrow(/ended \(3\).*no index/s);
  });
});
