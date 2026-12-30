import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { MOST, openAtRoot, run } from './root-patterns.ts';

const count = (query: string) => openAtRoot(query, ['program']);

describe('root-patterns', () => {
  it('counts each alternative under the root', () => {
    expect(count('(program (class name: (id) @name) @definition.class)')).toBe(1);
    expect(count('(program [(a) (b (c [(d) (e)])) (f)])')).toBe(3);
    expect(count('((program [(a) (b)]) (#eq? @x "(program [(a)])"))')).toBe(2);
    expect(count('(program (a))\n(program [(b) (c)])\n')).toBe(3);
  });

  it('counts nothing that starts elsewhere', () => {
    expect(count('((a (b) @name) @_top (#has-parent? @_top program))')).toBe(0);
    expect(count('(a (program (b)))\n(programs (c))')).toBe(0);
    expect(count('; `(program [(a) (b)])` keeps one open\n(a) @x ; "(program (a))"\n')).toBe(0);
  });

  it('reads a query that is cut short', () => {
    expect(count('(program [(a) (b')).toBe(2);
    expect(count('(a "')).toBe(0);
    expect(count('; no end')).toBe(0);
  });

  it('flags a query with one too many, and says how to write it', async () => {
    const list = (n: number) => `(program [${'(a) '.repeat(n)}])\n`;
    const fx = await fixture({
      'plugins/x/queries/facts.scm': list(MOST + 1),
      'plugins/y/queries/facts.scm': list(MOST),
      'plugins/z/queries/highlights.scm': list(MOST + 1),
      'plugins/python/queries/tags.scm': `(module [${'(a) '.repeat(MOST + 1)}])\n`,
      'plugins/ruby/queries/tags.scm': `(module [${'(a) '.repeat(MOST + 1)}])\n`,
    });
    try {
      const found = await run(fx.root);
      expect(found.map((f) => f.file).sort()).toEqual([
        'plugins/python/queries/tags.scm',
        'plugins/x/queries/facts.scm',
      ]);
      expect(found[0]?.message).toContain('#has-parent?');
    } finally {
      fx.dispose();
    }
  });
});
