import { describe, expect, it } from 'bun:test';

import { floors, fnv1a, jaccard, median, only, percentile, QaError, slope } from './stats.ts';
import { cell, markdownTable, mib, ms } from './table.ts';

describe('percentile', () => {
  it('uses nearest rank', () => {
    const v = [5, 1, 4, 2, 3];
    expect(percentile(v, 0)).toBe(1);
    expect(median(v)).toBe(3);
    expect(percentile(v, 99)).toBe(5);
    expect(percentile([10], 99)).toBe(10);
  });
  it('rejects an empty sample and an out-of-range p', () => {
    expect(() => percentile([], 50)).toThrow(QaError);
    expect(() => percentile([1], 101)).toThrow(QaError);
  });
});

describe('slope', () => {
  it('fits a line', () => {
    expect(
      slope([
        [0, 10],
        [1, 12],
        [2, 14],
      ]),
    ).toBeCloseTo(2);
    expect(
      slope([
        [0, 5],
        [1, 5],
        [2, 5],
      ]),
    ).toBe(0);
  });
  it('is zero without a trend to fit', () => {
    expect(slope([[1, 3]])).toBe(0);
    expect(
      slope([
        [1, 3],
        [1, 9],
      ]),
    ).toBe(0);
  });
});

describe('floors', () => {
  it('keeps the lowest sample of each window, at the window start', () => {
    expect(
      floors(
        [
          [0, 10],
          [0.2, 30],
          [0.4, 8],
          [0.5, 50],
          [0.9, 12],
          [1.1, 9],
        ],
        0.5,
        0,
        1.5,
      ),
    ).toEqual([
      [0, 8],
      [0.5, 12],
      [1, 9],
    ]);
  });

  it('ignores transient peaks a slope over raw samples would chase', () => {
    // A flat floor with a tall spike near the end of every other window.
    const pts = Array.from({ length: 120 }, (_, i): [number, number] => [
      i / 12,
      i % 12 === 11 && i > 60 ? 300 : 200,
    ]);
    expect(slope(pts)).toBeGreaterThan(1);
    expect(slope(floors(pts, 0.5, 0, 10))).toBe(0);
  });

  it('keeps only the windows wholly inside [from, to]', () => {
    const pts: Array<[number, number]> = [
      [0.3, 1],
      [0.6, 5],
      [1.2, 6],
      [1.6, 99],
    ];
    expect(floors(pts, 0.5, 0.3, 1.6)).toEqual([
      [0.5, 5],
      [1, 6],
    ]);
  });

  it('rejects a window that is not positive', () => {
    expect(() => floors([[0, 1]], 0, 0, 1)).toThrow(QaError);
  });
});

describe('set comparison', () => {
  it('jaccard and the one-sided lists', () => {
    const a = new Set(['x', 'y', 'z']);
    const b = new Set(['y', 'z', 'w']);
    expect(jaccard(a, b)).toBeCloseTo(0.5);
    expect(jaccard(new Set(), new Set())).toBe(1);
    expect(jaccard(a, new Set())).toBe(0);
    expect(only(a, b)).toEqual(['x']);
    expect(only(b, a)).toEqual(['w']);
  });
  it('fnv1a is stable', () => {
    expect(fnv1a('')).toBe(0x811c9dc5);
    expect(fnv1a('a')).toBe(0xe40c292c);
  });
});

describe('table', () => {
  it('renders aligned markdown and escapes pipes', () => {
    const t = markdownTable(
      ['a', 'bb'],
      [
        [1, 'x|y'],
        [null, true],
      ],
    );
    expect(t.split('\n')).toEqual([
      '| a | bb   |',
      '| - | ---- |',
      '| 1 | x\\|y |',
      '| — | yes  |',
    ]);
  });
  it('rejects a ragged row', () => {
    expect(() => markdownTable(['a'], [[1, 2]])).toThrow();
  });
  it('formats units', () => {
    expect(cell(1.234)).toBe('1.23');
    expect(ms(12.4)).toBe('12 ms');
    expect(ms(1500)).toBe('1.50 s');
    expect(mib(2048)).toBe('2 MiB');
    expect(ms(undefined)).toBe('—');
  });
});
