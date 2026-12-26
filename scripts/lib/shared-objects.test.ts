import { describe, expect, it } from 'bun:test';

import { dealShared, type Need } from './shared-objects.ts';

const need = (seconds: number, ...objects: string[]): Need => ({
  seconds,
  objects: new Set(objects),
});
const range = (name: string, n: number) =>
  Array.from({ length: n }, (_, i) => `${name}${String(i).padStart(3, '0')}.o`);

describe('the objects several shards need', () => {
  it('are each compiled by one shard, and what one shard needs by that one', () => {
    const { parts, own } = dealShared(
      [need(0, 'a.o', 'b.o', 'x.o'), need(0, 'a.o', 'b.o', 'c.o'), need(0, 'c.o', 'y.o', 'z.o')],
      1,
    );
    expect(parts.flat().sort()).toEqual(['a.o', 'b.o', 'c.o']);
    expect(own).toEqual([['x.o'], [], ['y.o', 'z.o']]);
  });

  it('go to the shard with the least to do: its tests and its own objects count', () => {
    const shared = range('s', 90);
    const { parts } = dealShared(
      [need(60, ...shared), need(0, ...shared), need(0, ...shared, ...range('own', 30))],
      2,
    );
    // 60 + 2n, 2n and 60 + 2n come to the same.
    expect(parts.map(({ length }) => length)).toEqual([20, 50, 20]);
  });

  it('may be compiled by a shard that does not need them: the others wait for them', () => {
    const { parts } = dealShared([need(9, 'a.o'), need(9, 'a.o'), need(0, 'y.o')], 1);
    expect(parts).toEqual([[], [], ['a.o']]);
  });

  it('go round in the order of their paths: a push changes neighbours', () => {
    const { parts } = dealShared([need(0, ...range('s', 6)), need(0, ...range('s', 6))], 1);
    expect(parts).toEqual([
      ['s000.o', 's002.o', 's004.o'],
      ['s001.o', 's003.o', 's005.o'],
    ]);
  });

  it('are none of one shard alone', () => {
    expect(dealShared([need(5, 'a.o', 'b.o')], 1)).toEqual({ parts: [[]], own: [['a.o', 'b.o']] });
  });
});
