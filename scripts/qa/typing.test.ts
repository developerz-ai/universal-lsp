import { describe, expect, it } from 'bun:test';
import { readdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { Scratch } from './lib/paths.ts';
import { halfTyped, placeOf, Run } from './typing.ts';

describe('what indexes half-typed files', () => {
  const group = {
    name: 'java',
    files: [{ name: 'A.java', text: 'record Square(double side) {}\n' }],
  };
  /** A run of a `ulsp init` that does `body`, given the folder as `$3`. */
  async function indexedBy(scratch: Scratch, body: string) {
    const bin = join(scratch.dir, 'ulsp');
    writeFileSync(bin, `#!/bin/sh\n${body}\n`, { mode: 0o755 });
    const run = new Run(bin, scratch, join(scratch.dir, 'out'), 4, 'a');
    await run.index(group);
    return run;
  }

  it('is no success where it refuses to index', async () => {
    using scratch = new Scratch('typing-test');
    const refused = indexedBy(scratch, 'echo no room >&2; exit 2');
    await expect(refused).rejects.toThrow(/init --no-marker .* exited 2: no room/);
  });

  it('is caught where it ends over several files, and over none alone', async () => {
    using scratch = new Scratch('typing-test');
    const several = '[ $(find "$3" -type f | wc -l) -gt 1 ] && kill -9 $$; exit 0';
    const { ended } = await indexedBy(scratch, several);
    expect(ended).toHaveLength(1);
    expect(ended[0]).toContain('java: ulsp init ends over 4 files together');
    expect(readdirSync(join(scratch.dir, 'out', '1-java'))).toHaveLength(4);
  });
});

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
