import { describe, expect, it } from 'bun:test';

import { halfTyped, placeOf } from './typing.ts';

describe('halfTyped', () => {
  const text = 'record Square(double side) {}\n';

  it('cuts off behind a token, and leaves one out, by turns', () => {
    const typed = halfTyped(text, 40, 'a');
    expect(typed).toHaveLength(40);
    for (const [i, { text: got, at }] of typed.entries()) {
      const [token = ''] = /^(\w+|[^\w\s])/.exec(text.slice(at)) ?? [];
      const whole = text.slice(0, at) + token;
      expect(got).toBe(i % 2 === 0 ? whole : text.slice(0, at) + text.slice(at + token.length));
    }
    expect(new Set(typed.map(({ text: got }) => got)).size).toBeGreaterThan(8);
  });

  it('draws the same by one seed, and others by another', () => {
    expect(halfTyped(text, 6, 'a')).toEqual(halfTyped(text, 6, 'a'));
    expect(halfTyped(text, 6, 'a')).not.toEqual(halfTyped(text, 6, 'b'));
  });

  it('has nothing to change in a text without a token', () => {
    expect(halfTyped(' \n\n', 3, 'a')).toEqual([]);
  });

  it('never cuts a character of two units in half', () => {
    for (const { text: got } of halfTyped('a = "😀😀😀"\n', 40, 'a'))
      expect(got.isWellFormed()).toBe(true);
  });
});

describe('placeOf', () => {
  it('counts lines, and units of UTF-16 in the line', () => {
    expect(placeOf('ab\n😀c', 0)).toEqual({ line: 0, character: 0 });
    expect(placeOf('ab\n😀c', 2)).toEqual({ line: 0, character: 2 });
    expect(placeOf('ab\n😀c', 5)).toEqual({ line: 1, character: 2 });
  });
});
