import { describe, expect, it } from 'bun:test';

import { mulberry32, type SoakMeasure, soakChecks } from './soak.ts';

const measure = (o: Partial<SoakMeasure> = {}): SoakMeasure => ({
  rss: Array.from({ length: 20 }, (_, i) => [i / 12, 50] as [number, number]),
  callMs: Array.from({ length: 100 }, () => 10),
  protocolErrors: [],
  syncProblems: [],
  edits: 10,
  syncs: 2,
  exitedEarly: false,
  ...o,
});

const verdict = (m: SoakMeasure, prefix: string) =>
  soakChecks(m).find((c) => c.name.startsWith(prefix))?.verdict;

describe('soak verdicts', () => {
  it('passes a flat, clean run', () => {
    expect(soakChecks(measure()).every((c) => c.verdict === 'pass')).toBe(true);
  });

  it('fails a leak but forgives warm-up growth', () => {
    const leak = measure({ rss: Array.from({ length: 20 }, (_, i) => [i, 50 + 5 * i]) });
    expect(verdict(leak, 'RSS flat')).toBe('fail');
    // Growth confined to the first 20% of samples is warm-up.
    const warm = measure({ rss: Array.from({ length: 20 }, (_, i) => [i, i < 4 ? 10 * i : 40]) });
    expect(verdict(warm, 'RSS flat')).toBe('pass');
  });

  it('needs at least two steady samples', () => {
    expect(verdict(measure({ rss: [[0, 1]] }), 'RSS flat')).toBe('fail');
  });

  it('fails on p99, protocol errors, sync problems and an early exit', () => {
    const slow = measure({ callMs: [...Array.from({ length: 98 }, () => 10), 900, 900] });
    expect(verdict(slow, 'tool-call p99')).toBe('fail');
    expect(verdict(measure({ protocolErrors: ['x'] }), 'zero protocol')).toBe('fail');
    expect(verdict(measure({ syncProblems: ['x'] }), 'every sync')).toBe('fail');
    expect(verdict(measure({ exitedEarly: true }), 'server alive')).toBe('fail');
  });
});

describe('mulberry32', () => {
  it('is deterministic per seed and stays in [0, 1)', () => {
    const a = mulberry32(42);
    const b = mulberry32(42);
    const xs = Array.from({ length: 1000 }, () => a());
    expect(xs.slice(0, 5)).toEqual(Array.from({ length: 5 }, () => b()));
    expect(xs.every((x) => x >= 0 && x < 1)).toBe(true);
    expect(mulberry32(1)()).not.toBe(mulberry32(2)());
  });
});
