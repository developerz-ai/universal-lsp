import { afterAll, describe, expect, it } from 'bun:test';
import { writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { scratchDir } from '../lib/scratch.ts';
import { REPO_ROOT } from './lib/paths.ts';
import { defectsOf, edited, PULL_LIST, type PullRun, parsePulls, pullReport } from './pull.ts';
import { differenceOf, graphOf, Places, saysOtherwise } from './pull-edges.ts';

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
    pulled: none,
    back: none,
    served: none,
    every: none,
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
  });
});
