import { describe, expect, it } from 'bun:test';

import { summariseTraces } from './time-trace.ts';

const source = (detail: string, dur: number) => ({ name: 'Source', dur, args: { detail } });

describe('summariseTraces', () => {
  it('sums a header over every unit that included it and ranks by total', () => {
    const summary = summariseTraces(
      [
        [
          { name: 'Total Frontend', dur: 900_000 },
          { name: 'Total Backend', dur: 100_000 },
          source('/usr/include/gtest/gtest.h', 600_000),
          source('/usr/include/c++/vector', 50_000),
        ],
        [
          { name: 'Total Frontend', dur: 700_000 },
          source('/usr/include/gtest/gtest.h', 500_000),
          // Parsed twice in one unit: still one unit, and both parses are paid for.
          source('/usr/include/c++/vector', 40_000),
          source('/usr/include/c++/vector', 10_000),
        ],
      ],
      10,
    );
    expect(summary.frontendMs).toBe(1600);
    expect(summary.backendMs).toBe(100);
    expect(summary.headers).toEqual([
      { header: '/usr/include/gtest/gtest.h', ms: 1100, units: 2 },
      { header: '/usr/include/c++/vector', ms: 100, units: 2 },
    ]);
  });

  it('reads begin/end pairs: an end closes the innermost open header', () => {
    const begin = (detail: string, ts: number) => ({
      name: 'Source',
      ph: 'b',
      ts,
      args: { detail },
    });
    const end = (ts: number) => ({ name: 'Source', ph: 'e', ts });
    const summary = summariseTraces(
      [[begin('outer.h', 1000), begin('inner.h', 2000), end(5000), end(11_000), end(99_000)]],
      10,
    );
    // outer.h includes inner.h, so its 10 ms contains inner.h's 3 ms. The stray
    // third end has nothing to close and charges nothing.
    expect(summary.headers).toEqual([
      { header: 'outer.h', ms: 10, units: 1 },
      { header: 'inner.h', ms: 3, units: 1 },
    ]);
  });

  it('keeps only the top n headers and ignores events that are not timings', () => {
    const summary = summariseTraces(
      [[source('a.h', 3000), source('b.h', 2000), source('c.h', 1000), { name: 'process_name' }]],
      2,
    );
    expect(summary.headers.map((h) => h.header)).toEqual(['a.h', 'b.h']);
  });
});
