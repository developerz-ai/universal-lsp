import { expect, it } from 'bun:test';

import { sampled } from './scip-sample.ts';

it('draws the same edges for a seed, whatever order they come in and whichever are gone', () => {
  const rows = Array.from({ length: 40 }, (_, i) => ({
    id: `a.cc:${i} f -calls-> function g b.h:7`,
    cause: '',
    example: '',
    silent: true,
    macroText: false,
    text: [],
  }));
  const ids = (from: typeof rows, seed: string) => sampled(from, seed, 10).edges.map((e) => e.id);
  const drawn = ids(rows, '1');
  expect(new Set(drawn).size).toBe(10);
  expect(ids([...rows].reverse(), '1')).toEqual(drawn);
  expect(ids(rows, '2')).not.toEqual(drawn);
  const without = rows.filter((r) => r.id !== drawn[0]);
  expect(ids(without, '1').slice(0, 9)).toEqual(drawn.slice(1));
  expect(sampled(rows, '1', 100)).toMatchObject({ of: 40 });
});
