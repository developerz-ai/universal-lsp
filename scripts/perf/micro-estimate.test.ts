import { describe, expect, it } from 'bun:test';

import { likelyRefused } from './micro-estimate.ts';

const pin = (value: number, tolerance = 0.03) => ({ value, tolerance, better: 'lower' as const });
const judge = (base: number, now: number, pinned: number, repinned = pinned) =>
  likelyRefused({ 'k.x': base }, { 'k.x': now }, { 'k.x': pin(pinned) }, { 'k.x': pin(repinned) });

describe('the estimate of the Micro gate', () => {
  it("moves the runner's pin by the ratio measured here, either way", () => {
    expect(judge(1000, 1020, 5000)).toEqual([]);
    expect(judge(1000, 1050, 5000)).toEqual([
      'k.x: 1000 at the base, 1050 now; 5.0% from its pin, 3.0% allowed',
    ]);
    expect(judge(1000, 900, 5000)[0]).toContain('-10.0% from its pin');
  });

  it('accepts a moved count whose pin moved with it, and refuses a pin moved alone', () => {
    expect(judge(1000, 1050, 5000, 5250)).toEqual([]);
    expect(judge(1000, 1000, 5000, 5250)).toHaveLength(1);
  });

  it('names a kernel with no pin, and judges none it cannot compare', () => {
    expect(likelyRefused({}, { 'new.x': 5 }, {}, {})).toEqual([
      'new.x: no pin in bench/baselines/micro.json',
    ]);
    expect(likelyRefused({}, { 'new.x': 5 }, {}, { 'new.x': pin(9) })).toEqual([]);
  });

  it('refuses an allocation where there was none', () => {
    expect(judge(0, 0, 0)).toEqual([]);
    expect(judge(0, 3, 0)).toHaveLength(1);
  });
});
