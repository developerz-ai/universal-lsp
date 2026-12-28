import { afterAll, describe, expect, it } from 'bun:test';
import { chmodSync, mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { runOrThrow } from '../lib/cmd.ts';
import { scratchDir } from '../lib/scratch.ts';
import { REPO_ROOT } from './lib/paths.ts';
import { ulsp } from './lib/ulsp.ts';
import {
  defectsOf,
  edited,
  local,
  PULL_LIST,
  type PullRun,
  parsePulls,
  pullOne,
  pullReport,
} from './pull.ts';
import { differenceOf, graphOf, Places, saysOtherwise } from './pull-edges.ts';
import { logSays } from './pull-served.ts';

const [from, to] = ['a'.repeat(40), 'b'.repeat(40)];
const project = { name: 'rack', url: 'https://github.com/rack/rack', from, to };

describe('the list of pulls', () => {
  it('has pairs of whole commits, each project once', async () => {
    const pulls = parsePulls(await Bun.file(join(REPO_ROOT, PULL_LIST)).json());
    expect(pulls.length).toBeGreaterThanOrEqual(10);
    expect(new Set(pulls.map((p) => p.name)).size).toBe(pulls.length);
  });

  it('refuses what would fetch something else, or pull nothing', () => {
    expect(parsePulls({ projects: [project] })).toEqual([project]);
    for (const wrong of [
      { from: 'main' },
      { to: from },
      { url: '--upload-pack=x' },
      { name: '../x' },
    ])
      expect(() => parsePulls({ projects: [{ ...project, ...wrong }] })).toThrow(PULL_LIST);
    for (const empty of [{}, { projects: [] }]) expect(() => parsePulls(empty)).toThrow(PULL_LIST);
  });
});

describe('the files that are edited first', () => {
  it('are the two that changed most, code before text, and no binary', () => {
    const rows = ['90\t9\tCHANGELOG.md', '1\t1\tlib/a.rb', '-\t-\tlogo.png', '7\t0\tlib/b c.rb'];
    expect(edited(`${rows.join('\0')}\0`)).toEqual(['lib/b c.rb', 'lib/a.rb']);
    expect(edited('3\t0\tREADME.md\0')).toEqual(['README.md']);
    expect(edited('')).toEqual([]);
  });
});

describe('two graphs of the same files', () => {
  const scratch = scratchDir('pull-edges-');
  afterAll(() => scratch[Symbol.dispose]());
  const node = (id: number, name: string, line = 1) =>
    ({ type: 'node', id, path: 'a.rb', line, kind: 'method', name }) as const;
  const edge = (a: number, b: number, provenance = 'resolved') =>
    ({ type: 'edge', from: a, to: b, kind: 'calls', provenance, candidates: 0 }) as const;
  const compare = async (synced: object[], fresh: object[]) => {
    const places = new Places();
    const read = (rows: object[], name: string) => {
      const file = join(scratch.dir, name);
      writeFileSync(file, rows.map((row) => `${JSON.stringify(row)}\n`).join(''));
      return graphOf(file, places);
    };
    return differenceOf(await read(synced, 's'), await read(fresh, 'f'), places);
  };

  it('are the same whatever the ids and the order', async () => {
    const same = await compare(
      [node(1, 'f'), node(2, 'g', 5), edge(1, 2)],
      [node(9, 'g', 5), node(7, 'f'), edge(7, 9)],
    );
    expect(same).toEqual({ stale: [], missing: [] });
  });

  it('have a file resolved for what its edges say, and not for the line they are on', async () => {
    const places = new Places();
    const read = (rows: object[]) => {
      const file = join(scratch.dir, 'says');
      writeFileSync(file, rows.map((row) => `${JSON.stringify(row)}\n`).join(''));
      return graphOf(file, places);
    };
    const all = (line: number, provenance = 'resolved') => [
      { ...node(3, 'a.rb', 0), kind: 'file' },
      ...[node(1, 'f', line), node(2, 'g', line + 5), edge(1, 2, provenance)],
    ];
    const before = await read(all(1));
    expect(saysOtherwise(before, await read(all(9)))).toBe(0);
    expect(saysOtherwise(before, await read(all(1, 'heuristic')))).toBe(1);
  });

  it('differ by a line that moved, a doubt, and one call of two', async () => {
    const g = [node(1, 'f'), node(2, 'g', 5)];
    const call = 'a.rb:1 method f -calls/resolved/0-> a.rb:5 method g';
    expect(await compare([...g, edge(1, 2)], [...g, edge(1, 2), edge(1, 2)])).toEqual({
      stale: [],
      missing: [call],
    });
    expect(await compare([...g, edge(1, 2)], [...g, edge(1, 2, 'heuristic')])).toEqual({
      stale: [call],
      missing: [call.replace('resolved', 'heuristic')],
    });
    expect(await compare([node(1, 'f')], [node(1, 'f', 2)])).toEqual({
      stale: ['a.rb:1 method f'],
      missing: ['a.rb:2 method f'],
    });
  });
});

describe('a run', () => {
  const step = (name: string, cpuMs: number, changed = 1) => ({
    name,
    cpuMs,
    changed,
    resolved: 25,
    problem: null as string | null,
  });
  const none = { stale: [], missing: [] };
  const clean: PullRun = {
    project: 'rack',
    files: 200,
    changed: 20,
    bytes: 0.25,
    otherwise: 22,
    edges: 4000,
    ...{ edit: none, edits: none, pulled: none, back: none, served: none },
    ...{ shifted: none, every: none },
    unread: 0,
    steps: [step('init', 1000), step('edit', 50), step('pull', 300, 19), step('again', 9, 0)],
  };

  it('is clean when every edge is as a fresh index has it', () => {
    expect(defectsOf(clean)).toEqual([]);
    const row = pullReport([clean]).split('\n').at(-1) ?? '';
    const cells = row.split('|').map((cell) => cell.trim());
    expect(cells.slice(1, 5)).toEqual(['rack', '200', '20', '4000']);
    expect(cells.slice(5, -1)).toEqual([
      ...['1.00 s', '50 ms, 5.0%', '—', '300 ms, 30.0%', '—'],
      ...['25%', '25', '22', '0'],
    ]);
  });

  it('says what an index threw away, an edge it kept or lost, and a change that was none', () => {
    const refused = { ...step('edit', 900), problem: 'cached resolutions unusable: x' };
    expect(defectsOf({ ...clean, steps: [refused] })).toEqual([
      'rack edit: cached resolutions unusable: x',
    ]);
    expect(defectsOf({ ...clean, pulled: { stale: ['e'], missing: [] } })).toEqual([
      'rack pull: 1 stale and 0 missing, such as e',
    ]);
    expect(defectsOf({ ...clean, back: { stale: [], missing: ['m', 'n'] } })).toEqual([
      'rack back: 0 stale and 2 missing, such as m',
    ]);
    expect(defectsOf({ ...clean, served: { stale: ['e'], missing: ['m'] } })).toEqual([
      'rack served: 1 stale and 1 missing, such as e',
    ]);
    expect(defectsOf({ ...clean, every: { stale: [], missing: ['m'] }, unread: 2 })).toEqual([
      'rack every file: 2 were not read',
      'rack every file: 0 stale and 1 missing, such as m',
    ]);
    for (const name of ['again', 'after the daemon'])
      expect(defectsOf({ ...clean, steps: [step(name, 9, 3)] })).toEqual([
        `rack ${name}: 3 files changed, and none did`,
      ]);
    expect(defectsOf({ ...clean, edits: { stale: ['e'], missing: [] } })).toEqual([
      'rack edits: 1 stale and 0 missing, such as e',
    ]);
    expect(defectsOf({ ...clean, shifted: { stale: ['e'], missing: [] } })).toEqual([
      'rack every file moved: 1 stale and 0 missing, such as e',
    ]);
  });

  it('is not clean when it compared nothing, or an answer does not say what changed', () => {
    expect(defectsOf({ ...clean, edges: 0 })).toEqual(['rack no edge was compared']);
    const still = clean.steps.map((s) => (s.name === 'init' ? s : { ...s, changed: 0 }));
    expect(defectsOf({ ...clean, steps: still })).toEqual([
      'rack pull: no file that is indexed changed',
    ]);
    const unsaid = { ...step('again', 9), changed: null };
    expect(defectsOf({ ...clean, steps: [unsaid] })).toEqual([
      'rack again: who knows how many files changed, and none did',
    ]);
  });
});

describe('the log of the daemon', () => {
  const scratch = scratchDir('pull-log-');
  afterAll(() => scratch[Symbol.dispose]());

  it('says what it resolved anew, and one without a line proves nothing', () => {
    const file = join(scratch.dir, 'daemon.log');
    expect(logSays(file)).toEqual([`the daemon wrote no log to ${file}`]);
    writeFileSync(file, '');
    expect(logSays(file)).toEqual([`the daemon wrote no log to ${file}`]);
    writeFileSync(file, 'listening on x\n');
    expect(logSays(file)).toEqual([]);
    writeFileSync(file, 'listening on x\ncached resolutions unusable: y\n');
    expect(logSays(file)).toEqual(['cached resolutions unusable: y']);
  });
});

/**
 * An index of `def name` and `use name` lines, kept in the cache as ulsp keeps its own. Of a file that
 * is edited alone, or that starts with a blank line, a sync leaves every definition where it was; the
 * next sync that has more to do puts that right.
 */
const FORGETFUL = String.raw`#!${process.execPath}
import { existsSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
const [verb, ...args] = process.argv.slice(2);
const saved = process.env.XDG_CACHE_HOME + '/index.json';
const old = existsSync(saved) ? JSON.parse(readFileSync(saved, 'utf8')) : {};
const say = (data) => console.log(JSON.stringify({ status: 'ok', summary: '', data, next: [] }));
if (verb === 'export') {
  const rows = [];
  const defs = new Map();
  for (const [path, { at }] of Object.entries(old)) {
    rows.push({ type: 'node', id: rows.length, path, line: 0, kind: 'file', name: path });
    for (const [name, line] of Object.entries(at)) {
      defs.set(name, rows.length);
      rows.push({ type: 'node', id: rows.length, path, line, kind: 'function', name });
    }
  }
  for (const [path, { uses }] of Object.entries(old))
    for (const name of uses) {
      const from = rows.find((r) => r.kind === 'file' && r.path === path).id;
      const edge = { kind: 'calls', provenance: 'resolved', candidates: 0 };
      rows.push({ type: 'edge', from, to: defs.get(name), ...edge });
    }
  writeFileSync(args.find((a) => a.endsWith('.jsonl')), rows.map((r) => JSON.stringify(r) + '\n').join(''));
  say({});
} else {
  const root = args.at(-1);
  const paths = readdirSync(root).filter((path) => path.endsWith('.txt'));
  const texts = paths.map((path) => [path, readFileSync(root + '/' + path, 'utf8')]);
  const changed = texts.filter(([path, text]) => old[path]?.text !== text).length;
  const index = {};
  for (const [path, text] of texts) {
    const at = {};
    const uses = [];
    text.split('\n').forEach((line, i) => {
      const [word, name] = line.split(' ');
      if (word === 'def') at[name] = i + 1;
      if (word === 'use') uses.push(name);
    });
    const was = old[path];
    const forgets = was && (changed === 0 || (was.text !== text && (changed === 1 || text[0] === '\n')));
    index[path] = { text, uses, at: forgets ? { ...at, ...was.at } : at };
  }
  writeFileSync(saved, JSON.stringify(index));
  say({ changed, resolved: changed });
}
`;

it('a pull is held to a fresh index at each stop, and counts what had to from the edits on', async () => {
  using scratch = scratchDir('qa-pull-');
  const at = (name: string) => join(scratch.dir, name);
  const [root, out, bin] = [at('repo'), at('out'), at('ulsp')];
  for (const dir of [root, out]) mkdirSync(dir);
  writeFileSync(bin, FORGETFUL);
  chmodSync(bin, 0o755);
  const commit = async (files: Record<string, string>) => {
    for (const [path, text] of Object.entries(files)) writeFileSync(join(root, path), text);
    await runOrThrow(['git', 'add', '.'], root);
    const who = ['-c', 'user.name=qa', '-c', 'user.email=qa@example.invalid'];
    await runOrThrow(['git', ...who, 'commit', '--quiet', '-m', 'x'], root);
  };
  await runOrThrow(['git', 'init', '--quiet'], root);
  await commit({
    ...{ 'a.txt': 'def a\nuse b\n', 'b.txt': 'def b\nuse a\n' },
    ...{ 'c.txt': 'def c\nuse a\n', 'd.txt': 'def d\n', 'e.txt': 'def e\nuse a\n' },
  });
  await commit({
    // The two that change most come alone, and use another name already then.
    ...{ 'a.txt': '-\n-\n-\n-\ndef a\nuse c\n', 'b.txt': '-\n-\n-\ndef b\nuse c\n' },
    ...{ 'c.txt': 'def c\nuse d\n', 'd.txt': 'def d\n-\n' },
  });

  const before = process.env.ULSP_BIN;
  process.env.ULSP_BIN = bin;
  try {
    const run = await pullOne(await local(root, 1), out, async (ctx, changes) => {
      for (const change of changes) await change();
      return (await ulsp(ctx, 'sync')).problem;
    });
    const wrong = (lines: string[]) => lines.map((line) => line.split(' ')[0]);
    expect(wrong(run.edit.stale)).toContain('a.txt:1');
    expect(wrong(run.edits.stale)).not.toContain('a.txt:1'); // the next sync put it right
    expect(wrong(run.edits.stale)).toContain('b.txt:1');
    expect(wrong(run.shifted.stale)).toContain('e.txt:1');
    expect(defectsOf(run).map((line) => line.split(':')[0])).toEqual([
      'repo first edit',
      'repo edits',
      'repo every file moved',
    ]);
    expect(run.otherwise).toBe(1); // c.txt: what a.txt and b.txt say was so before the pull
  } finally {
    if (before === undefined) delete process.env.ULSP_BIN;
    else process.env.ULSP_BIN = before;
  }
}, 60_000);
