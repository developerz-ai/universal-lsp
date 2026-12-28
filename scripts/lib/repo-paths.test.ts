import { describe, expect, it } from 'bun:test';

import { repoPaths } from './repo-paths.ts';

describe('repoPaths', () => {
  it('reads paths as the caller typed them: ./x, from a subdirectory, or absolute', () => {
    expect(repoPaths(['./engine/src/a.cpp'], '/repo', '/repo')).toEqual(['engine/src/a.cpp']);
    expect(repoPaths(['b.cpp', '/repo/docs/x.md'], '/repo', '/repo/engine/src')).toEqual([
      'engine/src/b.cpp',
      'docs/x.md',
    ]);
  });

  it('refuses a path outside the checkout, naming it', () => {
    expect(() => repoPaths(['../other/x.cpp'], '/repo', '/repo')).toThrow(/outside .*\/repo/);
  });
});
