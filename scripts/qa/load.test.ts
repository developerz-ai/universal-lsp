import { describe, expect, it } from 'bun:test';

import { minutesArg, parseArgs } from './lib/args.ts';
import {
  defines,
  type LoadMeasure,
  loadChecks,
  pathOf,
  perRepo,
  questions,
  sourceOf,
} from './load.ts';

const measure = (o: Partial<LoadMeasure> = {}): LoadMeasure => ({
  repos: ['a'],
  samples: [{ repo: 'a', ms: 5, warm: true }],
  stale: [],
  errors: [],
  refused: [],
  kills: 1,
  pids: [7, 7],
  lastPid: 7,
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
    expect(failed(measure({ pids: [7, 8], lastPid: 8 }))).toEqual(['one daemon for the whole run']);
    expect(failed(measure({ pids: [], lastPid: null }))).toEqual(['one daemon for the whole run']);
  });

  it('fails a daemon that threw away what its cache had saved', () => {
    expect(failed(measure({ refused: ['error cached resolutions unusable'] }))).toEqual([
      'what was saved is gone on from',
    ]);
  });

  it('fails a daemon that was gone at the end', () => {
    expect(failed(measure({ lastPid: null }))).toEqual(['one daemon for the whole run']);
  });

  it('fails a repository that never got an answer, however many others did', () => {
    const m = measure({ repos: ['a', 'b'] });
    expect(failed(m)).toEqual(['every repository served']);
    expect(loadChecks(m).find((c) => c.verdict === 'fail')?.detail).toBe('1: b');
  });

  it('fails a run in which no session was killed', () => {
    expect(failed(measure({ kills: 0 }))).toEqual(['sessions killed mid-request']);
  });

  it('fails a stale answer, a lost call and a run nobody answered', () => {
    expect(failed(measure({ stale: ['a: x'] }))).toEqual(['no stale answer']);
    expect(failed(measure({ errors: ['a: lost'] }))).toEqual(['every call answered']);
    expect(failed(measure({ samples: [] }))).toEqual(['every repository served']);
  });
});

describe('questions after a burst of writes', () => {
  it('ask for every function written, the last one first', () => {
    expect(questions(['w0', 'w1', 'w2'], 'known')).toEqual(['w2', 'w1', 'w0']);
    expect(questions([], 'known')).toEqual(['known']);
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

describe('a long run', () => {
  it('is reported however many calls it made', () => {
    const samples = Array.from({ length: 1_000_000 }, (_, i) => ({
      repo: 'a',
      ms: i % 1000,
      warm: true,
    }));
    expect(perRepo(samples, () => true)[0]).toMatchObject({ calls: 1_000_000, max: 999 });
  });

  it('has an end', () => {
    const minutes = (...args: string[]) => minutesArg(parseArgs(args), 'load', 3);
    for (const raw of ['Infinity', '1e308', 'NaN', '0', '-1', 'ten', '']) {
      expect(() => minutes(raw)).toThrow('load minutes');
    }
    expect(minutes('0.5')).toBe(0.5);
    expect(minutes()).toBe(3);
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
