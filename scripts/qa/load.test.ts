import { describe, expect, it } from 'bun:test';

import { defines, type LoadMeasure, loadChecks, pathOf, perRepo, sourceOf } from './load.ts';

const measure = (o: Partial<LoadMeasure> = {}): LoadMeasure => ({
  samples: [{ repo: 'a', ms: 5, warm: true }],
  stale: [],
  errors: [],
  kills: 1,
  pids: [7, 7],
  memory: [],
  ...o,
});
const failed = (m: LoadMeasure) =>
  loadChecks(m)
    .filter((c) => c.verdict === 'fail')
    .map((c) => c.name);

describe('load verdicts', () => {
  it('passes a clean run', () => {
    expect(failed(measure())).toEqual([]);
  });

  it('fails a daemon that died and was spawned again, or never ran', () => {
    expect(failed(measure({ pids: [7, 8] }))).toEqual(['one daemon for the whole run']);
    expect(failed(measure({ pids: [] }))).toEqual(['one daemon for the whole run']);
  });

  it('fails a stale answer, a lost call and a run nobody answered', () => {
    expect(failed(measure({ stale: ['a: x'] }))).toEqual(['no stale answer']);
    expect(failed(measure({ errors: ['a: lost'] }))).toEqual(['every call answered']);
    expect(failed(measure({ samples: [] }))).toEqual(['every repository served']);
  });
});

describe('a fresh answer', () => {
  it('shows the definition; a miss that repeats the question is none', () => {
    expect(defines('#1 function r0n1 src/a.ts:1  function r0n1()', 'r0n1')).toBe(true);
    expect(defines('summary: 0 matches for "r0n1"', 'r0n1')).toBe(false);
    expect(defines('#1 function r0n12 src/a.ts:1', 'r0n1')).toBe(false);
  });
});

describe('load report', () => {
  it('keeps a repository with no matching sample in the table', () => {
    const samples = [
      { repo: 'b', ms: 1, warm: false },
      { repo: 'a', ms: 3, warm: true },
      { repo: 'a', ms: 9, warm: true },
    ];
    expect(perRepo(samples, (s) => s.warm)).toEqual([
      { repo: 'a', calls: 2, p50: 3, p99: 9, max: 9 },
      { repo: 'b', calls: 0, p50: null, p99: null, max: null },
    ]);
  });
});

describe('generated repositories', () => {
  it('import the file before them, across directories', () => {
    expect(pathOf(50)).toBe('src/d1/f50.ts');
    expect(sourceOf(2, 50)).toContain("import { r2f49a } from '../d0/f49';");
    expect(sourceOf(2, 51)).toContain("import { r2f50a } from './f50';");
    expect(sourceOf(2, 0)).not.toContain('import');
  });
});
