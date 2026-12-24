import { describe, expect, it } from 'bun:test';

import type { Test } from './ctest-list.ts';
import { batchesOf } from './test-batches.ts';

const test = (suite: string, filter: string, over: Partial<Test> = {}): Test => ({
  name: `${suite}.${filter}`,
  suite,
  filter,
  argv: [`/${suite}`, `--gtest_filter=${filter}`],
  cwd: '/',
  env: {},
  passes: [],
  slots: 1,
  isolated: false,
  ...over,
});
const many = (suite: string, group: string, count: number) =>
  Array.from({ length: count }, (_, i) => test(suite, `${group}.t${i}`));
const names = (tests: readonly Test[]) => tests.map(({ name }) => name);
const each = (tests: readonly Test[], seconds: number) =>
  new Map(tests.map(({ name }) => [name, seconds]));

describe('test batches', () => {
  it('hold every test once, one binary each, in its order', () => {
    const tests = [...many('a', 'A', 30), ...many('b', 'B', 7), ...many('a', 'C', 5)];
    const batches = batchesOf(tests, each(tests, 1));
    expect(names(batches.flatMap((batch) => batch.tests)).sort()).toEqual(names(tests).sort());
    for (const { tests: held } of batches) {
      expect(new Set(held.map(({ suite }) => suite)).size).toBe(1);
      const at = held.map((one) => tests.indexOf(one));
      expect(at).toEqual([...at].sort((x, y) => x - y));
    }
  });

  it('are as many as the cost needs: one for a cheap suite, more for a dear one', () => {
    const count = (n: number, seconds: number) => {
      const tests = many('a', 'A', n);
      return batchesOf(tests, each(tests, seconds), 5).length;
    };
    expect(count(400, 0.001)).toBe(1);
    expect(count(100, 1)).toBe(20);
    expect(count(3, 60)).toBe(3);
  });

  it('end where a gtest suite ends, when that is near', () => {
    const tests = [...many('a', 'A', 4), ...many('a', 'B', 6)];
    const batches = batchesOf(tests, each(tests, 1), 5).map((batch) => names(batch.tests));
    expect(batches.map((batch) => batch.length).sort()).toEqual([4, 6]);
    expect(batches).toContainEqual(names(tests.slice(0, 4)));
  });

  it('hold a suite whole when it is one batch, wherever its gtest suites end', () => {
    // As --shuffle asks for it, and as a suite of about one batch's work is.
    const tests = [...many('a', 'A', 8), ...many('a', 'B', 1), ...many('a', 'C', 1)];
    for (const [seconds, aim] of [
      [1, Number.POSITIVE_INFINITY],
      [0.6, 5],
    ] as const)
      expect(batchesOf(tests, each(tests, seconds), aim).map((b) => names(b.tests))).toEqual([
        names(tests),
      ]);
  });

  it('keep a process for each isolated test, each that is no gtest, and each environment', () => {
    const plain = test('c', 'x', { filter: undefined, argv: ['/c'] });
    const tests = [
      ...many('a', 'A', 2).map((one) => ({ ...one, isolated: true })),
      ...[plain, { ...plain, name: 'c.y' }],
      ...many('d', 'D', 2),
      ...many('d', 'E', 2).map((one) => ({ ...one, env: { LEVEL: '2' } })),
    ];
    expect(
      batchesOf(tests)
        .map((batch) => batch.tests.length)
        .sort(),
    ).toEqual([1, 1, 1, 1, 2, 2]);
  });

  it('start with those that want the most workers, then the longest', () => {
    const wide = test('w', 'W.t', { slots: 4 });
    const tests = [test('a', 'A.t'), test('b', 'B.t'), wide];
    const times = new Map([
      ['a.A.t', 1],
      ['b.B.t', 9],
      ['w.W.t', 0.1],
    ]);
    expect(batchesOf(tests, times).map(({ tests: [one] }) => one?.suite)).toEqual(['w', 'b', 'a']);
  });
});
