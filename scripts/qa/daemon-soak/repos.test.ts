import { describe, expect, it } from 'bun:test';

import { awayRef, definedNames, foundMarker, inScratch, markerFile, samplePaths } from './repos.ts';

describe('what an agent asks about', () => {
  it('is what the sources define, once each, short names aside', () => {
    const src =
      'class Runner\n  def run_all\n  def run_all\nend\nfn go() {}\nexport function loadMain() {}';
    expect(definedNames(src)).toEqual(['Runner', 'run_all', 'loadMain']);
  });

  it('is sampled the same way on every run, whatever the listing order', () => {
    const paths = Array.from({ length: 50 }, (_, i) => `src/f${i}.rb`);
    expect(samplePaths(paths, 5)).toEqual(samplePaths(paths.toReversed(), 5));
    expect(samplePaths(paths, 5)).toHaveLength(5);
  });
});

describe('the files an agent writes', () => {
  it('define the name in the repository language, under __soak__', () => {
    expect(markerFile('ruby', 1, 2, 'soak_x')).toEqual({
      path: '__soak__/a1/w2.rb',
      text: 'def soak_x\n  1\nend\n',
    });
    expect(markerFile('python', 0, 0, 'soak_x').path).toBe('__soak__/a0/w0.py');
    expect(markerFile('markdown', 0, 0, 'soak_x').text).toContain('export function soak_x');
  });

  it('are found in an answer only as the exact name in the file written', () => {
    const answer = '#46 method soak_r1_t3 __soak__/a0/w0.rb:1  def soak_r1_t3';
    const path = '__soak__/a0/w0.rb';
    expect(foundMarker(answer, 'soak_r1_t3', path)).toBe(true);
    expect(foundMarker(answer, 'r1_t3', path)).toBe(false);
    expect(foundMarker(answer, 'soak_r1_t3', '__soak__/a0/w0.r')).toBe(false);
    expect(foundMarker(answer, 'soak_r1_t3', '__soak__/a0/w0Xrb')).toBe(false);
    expect(foundMarker('#46 method soak_r1_t30 __soak__/a0/w0.rb:1', 'soak_r1_t3', path)).toBe(
      false,
    );
    expect(foundMarker('summary: 0 matches for "soak_r1_t3"', 'soak_r1_t3', path)).toBe(false);
  });

  it('never land outside the scratch directory', () => {
    expect(inScratch('/tmp/s', '/tmp/s/repos/r0/a.ts')).toBe('/tmp/s/repos/r0/a.ts');
    for (const bad of ['/tmp/s', '/tmp/sx/a.ts', '/tmp/s/../home/a.ts', '/home/u/repo/a.ts'])
      expect(() => inScratch('/tmp/s', bad)).toThrow('outside the soak');
  });
});

describe('a branch switch', () => {
  const head = 'aaa';
  it('goes to the newest other branch', () => {
    const branches = [
      { ref: 'origin/main', sha: 'aaa' },
      { ref: 'origin/feature', sha: 'bbb' },
      { ref: 'origin/old', sha: 'ccc' },
    ];
    expect(awayRef(head, branches, 100)).toBe('origin/feature');
  });

  it('goes back in history when no branch differs, and nowhere with one commit', () => {
    expect(awayRef(head, [{ ref: 'origin/main', sha: 'aaa' }], 100)).toBe('HEAD~20');
    expect(awayRef(head, [], 5)).toBe('HEAD~4');
    expect(awayRef(head, [], 1)).toBeNull();
  });
});
