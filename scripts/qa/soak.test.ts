import { describe, expect, it } from 'bun:test';

import { QaError, slope } from './lib/stats.ts';
import {
  levelSettled,
  mulberry32,
  passBudgetMib,
  SOAK_BUDGET,
  type SoakMeasure,
  settleVerdict,
  soakChecks,
  toolRows,
} from './soak.ts';

const flat = Array.from({ length: 20 }, (_, i) => [i / 12, 50] as [number, number]);
// The run ends one 5 s sample period after the last sample unless a test says when.
const measure = (o: Partial<SoakMeasure> = {}): SoakMeasure => ({
  rss: flat,
  anon: flat,
  callMs: { search: Array.from({ length: 100 }, () => 10) },
  warmup: [220, 250, 251],
  passFiles: 2400,
  heapBefore: { usedMib: 150, areaMib: 270, waitingMib: 3, leftMib: 0 },
  heapAfter: { usedMib: 151, areaMib: 290, waitingMib: 9, leftMib: 20 },
  protocolErrors: [],
  syncProblems: [],
  edits: 10,
  syncs: 2,
  exitedEarly: false,
  hostLoad: 3,
  minutes: Math.max(...(o.anon ?? flat).map(([t]) => t)) + 1 / 12,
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

  it('fits only whole windows inside the run: a sample past the deadline is no window', () => {
    // Flat for 10 min; a call still in flight keeps the sampler going for one
    // transient sample just after the deadline, alone in its window.
    const anon = Array.from({ length: 120 }, (_, i): [number, number] => [i / 12, 250]);
    anon.push([10.02, 310]);
    expect(verdict(measure({ anon, minutes: 10 }), 'anon RSS floor')).toBe('pass');
  });

  it('counts warm-up over the run only: post-deadline samples do not move the cutoff', () => {
    // 1.6 min flat, sampled every 5 s: warm-up ends at 0.33 min, leaving the floor
    // windows at 0.5 and 1.0. A call stuck past the deadline adds 15 more samples;
    // counted, they would push the cutoff past 0.5 and leave one window.
    const anon = Array.from({ length: 20 }, (_, i): [number, number] => [i / 12, 250]);
    for (let i = 0; i < 15; i++) anon.push([1.6 + i / 12, 250]);
    expect(verdict(measure({ anon, minutes: 1.6 }), 'anon RSS floor')).toBe('pass');
  });

  it('needs at least two steady floor windows', () => {
    expect(verdict(measure({ anon: [[0, 1]] }), 'anon RSS floor')).toBe('fail');
  });

  it('holds the live heap to the same limit, and says when it could not be read', () => {
    // A minute and 40 s of run allow 1.7 MiB; the RSS is flat all the while.
    const at = (usedMib: number) =>
      measure({ heapAfter: { usedMib, areaMib: 270, waitingMib: 0, leftMib: 0 } });
    expect(verdict(at(151.5), 'live heap')).toBe('pass');
    expect(verdict(at(155), 'live heap')).toBe('fail');
    const unread = (broken: boolean) => measure({ heapAfter: { why: 'needs gdb', broken } });
    expect(verdict(unread(false), 'live heap')).toBe('gap');
    // It has all that it needs and reads nothing: that was a gap for months, and nobody looked.
    expect(verdict(unread(true), 'live heap')).toBe('fail');
    const heapBefore = { why: 'needs gdb', broken: false };
    expect(verdict({ ...unread(true), heapBefore }, 'live heap')).toBe('fail');
  });

  it('fails on p99, protocol errors, sync problems and an early exit', () => {
    const slow = measure({
      callMs: { search: [...Array.from({ length: 98 }, () => 10), 900, 900] },
    });
    expect(verdict(slow, 'tool-call p99')).toBe('fail');
    expect(verdict(measure({ protocolErrors: ['x'] }), 'zero protocol')).toBe('fail');
    expect(verdict(measure({ syncProblems: ['x'] }), 'every sync')).toBe('fail');
    expect(verdict(measure({ exitedEarly: true }), 'server alive')).toBe('fail');
  });
});

describe('calls by tool', () => {
  const callMs = {
    search: Array.from({ length: 60 }, () => 5),
    map: Array.from({ length: 60 }, () => 250),
    relations: [...Array.from({ length: 50 }, () => 20), ...Array.from({ length: 10 }, () => 480)],
  };

  it('puts the tool with the most calls over the budget first', () => {
    // `map` has the highest median, and no part in the tail.
    expect(toolRows(callMs)).toEqual([
      { tool: 'relations', calls: 60, p50: 20, p99: 480, max: 480, over: 10 },
      { tool: 'map', calls: 60, p50: 250, p99: 250, max: 250, over: 0 },
      { tool: 'search', calls: 60, p50: 5, p99: 5, max: 5, over: 0 },
    ]);
    expect(toolRows({})).toEqual([]);
  });

  it('judges the p99 over all of them and names whose the tail is', () => {
    const check = soakChecks(measure({ callMs })).find((c) => c.name.startsWith('tool-call p99'));
    expect(check?.verdict).toBe('fail');
    expect(check?.detail).toContain('most by relations (p99 480 ms)');
    expect(verdict(measure({ callMs: {} }), 'tool-call p99')).toBe('fail');
  });
});

describe('warm-up level', () => {
  it('is settled once a pass adds no more than the run may drift over as many edits', () => {
    // 2400 edits at four a second are ten minutes: 1 MiB/min allows 10 MiB.
    expect(passBudgetMib(2400)).toBeCloseTo(10 * SOAK_BUDGET.rssSlopeMibPerMin);
    expect(levelSettled([], 2400)).toBe(false);
    expect(levelSettled([220], 2400)).toBe(false);
    expect(levelSettled([220, 250], 2400)).toBe(false);
    expect(levelSettled([220, 250, 259], 2400)).toBe(true);
    expect(levelSettled([220, 250, 240], 2400)).toBe(true);
  });

  it('fails a leak per edit that never settles, however flat the run after it looks', () => {
    // 5 KiB an edit, over the 4.3 KiB that 1 MiB/min is at four edits a second.
    const warmup = Array.from({ length: 7 }, (_, i) => 220 + (i * 2400 * 5) / 1024);
    expect(verdict(measure({ warmup }), 'resting level settled')).toBe('fail');
    expect(verdict(measure(), 'resting level settled')).toBe('pass');
  });
});

describe('warm-up settle', () => {
  const reply = (text: string, isError = false) => ({
    jsonrpc: '2.0',
    id: 7,
    result: { content: [{ type: 'text', text }], isError },
  });

  it('reads ok and partial from the frame status', () => {
    expect(settleVerdict(reply('status: ok\nsummary: epoch 3, 1 files changed\n'), 7)).toBe('ok');
    expect(settleVerdict(reply('status: partial\nsummary: still integrating\n'), 7)).toBe(
      'partial',
    );
  });

  it('refuses a JSON-RPC error, a tool error and an unknown status', () => {
    const rpcError = { jsonrpc: '2.0', id: 7, error: { code: -32603, message: 'boom' } };
    expect(() => settleVerdict(rpcError, 7)).toThrow(QaError);
    expect(() => settleVerdict(reply('status: error\nsummary: x\n', true), 7)).toThrow(QaError);
    expect(() => settleVerdict(reply('no frame at all'), 7)).toThrow(QaError);
    expect(() => settleVerdict(reply('status: ok\n'), 8)).toThrow(QaError);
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
