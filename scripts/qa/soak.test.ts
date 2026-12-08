import { describe, expect, it } from 'bun:test';

import { slope } from './lib/stats.ts';
import { mulberry32, type SoakMeasure, soakChecks } from './soak.ts';

const flat = Array.from({ length: 20 }, (_, i) => [i / 12, 50] as [number, number]);
const measure = (o: Partial<SoakMeasure> = {}): SoakMeasure => ({
  rss: flat,
  anon: flat,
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
    const leak = measure({ anon: Array.from({ length: 20 }, (_, i) => [i, 50 + 5 * i]) });
    expect(verdict(leak, 'anon RSS floor')).toBe('fail');
    // Growth confined to the first 20% of samples is warm-up.
    const warm = measure({ anon: Array.from({ length: 20 }, (_, i) => [i, i < 4 ? 10 * i : 40]) });
    expect(verdict(warm, 'anon RSS floor')).toBe('pass');
  });

  it('fails a slow leak under transient peaks', () => {
    // 1.5 MiB/min of resting growth, a 60 MiB transient every 4th sample.
    const anon = Array.from({ length: 120 }, (_, i): [number, number] => [
      i / 12,
      200 + (1.5 * i) / 12 + (i % 4 === 3 ? 60 : 0),
    ]);
    expect(verdict(measure({ anon }), 'anon RSS floor')).toBe('fail');
  });

  it('passes a flat heap whose transients land late, and ignores file-backed growth', () => {
    // The resting level is flat; the spikes cluster in the second half (a raw
    // least-squares slope reads them as growth), and VmRSS climbs with pages of
    // the mapped binary and cache.
    const anon = Array.from({ length: 120 }, (_, i): [number, number] => [
      i / 12,
      i > 60 && i % 3 === 0 ? 290 : 250,
    ]);
    const rss = anon.map(([t, a]): [number, number] => [t, a + 30 + 2 * t]);
    expect(slope(anon.slice(24))).toBeGreaterThan(1);
    expect(verdict(measure({ anon, rss }), 'anon RSS floor')).toBe('pass');
  });

  it('needs at least two steady floor windows', () => {
    expect(verdict(measure({ anon: [[0, 1]] }), 'anon RSS floor')).toBe('fail');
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
