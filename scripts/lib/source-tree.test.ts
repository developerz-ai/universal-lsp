import { expect, it } from 'bun:test';
import { mkdirSync, symlinkSync } from 'node:fs';

import { fixture } from './fixture.ts';
import { REPO_ROOT } from './git.ts';
import { sourceTree } from './source-tree.ts';

const FILES = {
  'engine/src/a.cpp': 'a',
  'engine/include/a.hpp': 'a.hpp',
  'docs/b.md': 'b',
  'c.md': 'c',
  '.hidden/d.md': 'd',
  'build/dev/e.md': 'e',
  'node_modules/x/f.md': 'f',
  'packages/x/node_modules/y/g.md': 'g',
  'tmp/h.md': 'h',
  'engine/build/i.md': 'i',
};

it('lists what a glob over the checkout does, less what is built, fetched or hidden', async () => {
  const fx = await fixture(FILES);
  try {
    symlinkSync('c.md', `${fx.root}/link.md`);
    symlinkSync('docs', `${fx.root}/more`);
    const tree = sourceTree(fx.root);
    expect(tree.files('**/*.md')).toEqual(['c.md', 'docs/b.md', 'engine/build/i.md']);
    expect(tree.files('{engine,cli}/**/*.{cpp,hpp}', 'c.md', '*.md')).toEqual([
      'c.md',
      'engine/include/a.hpp',
      'engine/src/a.cpp',
    ]);
    expect(tree.text('engine/src/a.cpp')).toBe('a');
    expect(() => tree.text('engine/src/gone.cpp')).toThrow(/ENOENT/);
  } finally {
    fx.dispose();
  }
});

it('reads this checkout once, and a fixture each time a guard is run on it', async () => {
  expect(sourceTree(REPO_ROOT)).toBe(sourceTree(REPO_ROOT));
  const fx = await fixture({ 'a.md': 'before' });
  try {
    expect(sourceTree(fx.root).text('a.md')).toBe('before');
    await Bun.write(`${fx.root}/a.md`, 'after');
    mkdirSync(`${fx.root}/new`);
    await Bun.write(`${fx.root}/new/b.md`, '');
    expect(sourceTree(fx.root).text('a.md')).toBe('after');
    expect(sourceTree(fx.root).files('**/*.md')).toEqual(['a.md', 'new/b.md']);
  } finally {
    fx.dispose();
  }
});
