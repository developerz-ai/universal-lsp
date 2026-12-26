import { describe, expect, it } from 'bun:test';
import { join } from 'node:path';

import {
  BIG_LIST,
  type BigProject,
  defectOf,
  parseProjects,
  placesHold,
  questions,
  report,
} from './big.ts';
import { REPO_ROOT } from './lib/paths.ts';
import type { Timed } from './lib/proc.ts';
import { QaError } from './lib/stats.ts';

const PROJECT: BigProject = {
  name: 'shop',
  language: 'Ruby',
  url: 'https://github.com/acme/shop',
  commit: 'a'.repeat(40),
  symbols: ['Till#open', 'Till'],
  file: 'lib/till.rb',
  question: 'how does the till open',
};

const RAN: Timed = {
  argv: [],
  code: 0,
  signal: null,
  stdout: '',
  stderr: '',
  ms: 5,
  rssKib: 1024,
  cpuMs: 4,
  timedOut: false,
};

describe('the list of large projects', () => {
  it('has public ones, each once and at a whole commit', async () => {
    const projects = parseProjects(await Bun.file(join(REPO_ROOT, BIG_LIST)).json());
    expect(projects.length).toBeGreaterThan(0);
    expect(new Set(projects.map((p) => p.name)).size).toBe(projects.length);
  });

  it('takes no branch, no other host and no path for a name', () => {
    for (const wrong of [
      { commit: 'main' },
      { url: 'https://example.com/acme/shop' },
      { url: 'https://github.com/acme/shop --upload-pack=x' },
      { name: '../shop' },
      { symbols: ['Till'] },
    ]) {
      expect(() => parseProjects({ projects: [{ ...PROJECT, ...wrong }] })).toThrow(QaError);
    }
  });
});

describe('what an answer says of the code', () => {
  const data = {
    subject: { name: 'Shop::Till#open' },
    incoming: [
      { path: 'lib/cash.rb', use_lines: [2, 3] },
      { path: 'lib/gone.rb', use_lines: [1] },
      { path: 'lib/none.rb' },
    ],
  };
  const files: Record<string, string[]> = { 'lib/cash.rb': ['def pay', '  till.open', 'end'] };

  it('holds where the name stands on the line, and no file is taken on trust', () => {
    expect(placesHold(data, (path) => files[path] ?? null)).toEqual({
      checked: 3,
      wrong: ['lib/cash.rb:3', 'lib/gone.rb:1'],
    });
  });

  it('has nothing to check without an answer', () => {
    expect(placesHold(undefined, () => null)).toEqual({ checked: 0, wrong: [] });
  });
});

describe('a defect', () => {
  it('is a crash, a timeout or an internal error, and no "none here"', () => {
    expect(defectOf('affected', RAN)).toBeNull();
    expect(defectOf('affected', { ...RAN, code: 1 })).toBeNull();
    expect(defectOf('explore', { ...RAN, code: 2 })).toBeNull();
    expect(defectOf('map', { ...RAN, code: 4, stderr: 'a\nlast\n' })).toBe('exit 4: last');
    expect(defectOf('map', { ...RAN, code: 139, signal: 'SIG11' })).toBe('crashed: SIG11');
    expect(defectOf('map', { ...RAN, timedOut: true, ms: 90_000 })).toBe('no answer in 90.00 s');
  });

  it('is a symbol of the list that is not found, or is several', () => {
    const asked = questions(PROJECT).filter(([, args]) =>
      args.some((arg) => PROJECT.symbols.includes(arg)),
    );
    expect(asked.length).toBe(4);
    for (const [name] of asked) {
      expect(defectOf(name, RAN)).toBeNull();
      expect(defectOf(name, { ...RAN, code: 1, stdout: 'no symbol\n' })).toBe('exit 1: no symbol');
      expect(defectOf(name, { ...RAN, code: 2, stderr: 'several\n- a' })).toBe('exit 2: several');
    }
  });
});

describe('the report', () => {
  const ran = (took: number, defect: string | null, right: number) => ({
    project: 'shop',
    files: 3,
    symbols: 9,
    steps: ['init', 'relations'].map((name) => ({
      name,
      ms: took,
      cpuMs: 1,
      rssKib: 2048,
      code: 0,
      firstLine: '',
      defect: name === 'init' ? null : defect,
    })),
    places: { checked: 4, wrong: Array.from({ length: 4 - right }, () => 'a:1') },
  });

  it('has both versions side by side', () => {
    const table = report([ran(100, null, 4)], [ran(300, 'crashed: SIG11', 3)]);
    expect(table).toContain('300 ms → 100 ms');
    expect(table).toContain('FAILED → 100 ms');
    expect(table).toContain('3/4 → 4/4');
  });

  it('has the column of a question that the first project never came to', () => {
    const stopped = ran(9, 'crashed: SIG11', 4);
    const first = { ...stopped, project: 'stand', steps: stopped.steps.slice(0, 1) };
    const table = report([first, ran(100, null, 4)], []);
    expect(table).toContain('| relations |');
    expect(table).toContain('100 ms');
  });

  it('has one version alone where no other ran', () => {
    expect(report([ran(100, null, 4)], [])).not.toContain('→');
  });
});
