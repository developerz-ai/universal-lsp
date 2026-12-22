import { describe, expect, it } from 'bun:test';
import {
  existsSync,
  mkdirSync,
  readdirSync,
  readFileSync,
  symlinkSync,
  writeFileSync,
} from 'node:fs';
import { join } from 'node:path';

import { Scratch } from '../lib/paths.ts';
import {
  awayRef,
  cloneRepo,
  definedNames,
  foundMarker,
  inScratch,
  markerFile,
  sampledNames,
  samplePaths,
  switchBranch,
  writeIn,
} from './repos.ts';

function fixtureGit(root: string) {
  return (...args: string[]) => {
    const r = Bun.spawnSync([
      'git',
      '-C',
      root,
      '-c',
      'user.name=QA',
      '-c',
      'user.email=qa@example.com',
      '-c',
      'commit.gpgSign=false',
      '-c',
      `core.hooksPath=${join(root, 'no-hooks')}`,
      ...args,
    ]);
    if (r.exitCode !== 0) throw new Error(`git ${args.join(' ')}: ${r.stderr.toString()}`);
    return r.stdout.toString().trim();
  };
}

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

  it('never follow a symlink, in a directory or as the file itself', () => {
    using scratch = new Scratch('soak-symlink');
    const outside = join(scratch.dir, 'outside');
    const s = join(scratch.dir, 'scratch');
    const root = join(s, 'repos', 'r0');
    mkdirSync(outside);
    mkdirSync(root, { recursive: true });
    // A tracked symlink where the marker directory goes, as a clone checks it out.
    symlinkSync(outside, join(root, '__soak__'));
    expect(() => writeIn(s, root, '__soak__/a0/w0.rb', 'x')).toThrow('symlink');
    mkdirSync(join(root, 'lib'));
    symlinkSync(join(outside, 'target.rb'), join(root, 'lib', 'w1.rb'));
    expect(() => writeIn(s, root, 'lib/w1.rb', 'x')).toThrow('symlink');
    // The clone root itself, below the scratch directory.
    symlinkSync(outside, join(s, 'repos', 'r1'));
    expect(() => writeIn(s, join(s, 'repos', 'r1'), 'a.rb', 'x')).toThrow('symlink');
    expect(readdirSync(outside)).toEqual([]);

    writeIn(s, root, 'deep/er/w2.rb', 'one');
    writeIn(s, root, 'deep/er/w2.rb', 'two');
    expect(readFileSync(join(root, 'deep/er/w2.rb'), 'utf8')).toBe('two');
  });
});

describe('a clone', () => {
  it('lists paths verbatim, reads a bounded prefix of each file, and stops at the name budget', async () => {
    using scratch = new Scratch('soak-clone');
    const src = join(scratch.dir, 'src');
    mkdirSync(src);
    const git = fixtureGit(src);
    git('init', '-q');
    writeFileSync(join(src, 'résumé.md'), 'class ResumeHeading\n');
    writeFileSync(join(src, 'notes.md'), `${'x'.repeat(2 << 20)}\nclass LateDefinition\n`);
    git('add', '.');
    git('commit', '-qm', 'one');
    const s = join(scratch.dir, 's');
    mkdirSync(s);
    const repo = await cloneRepo(src, s, 0);
    expect(repo.names).toEqual(['ResumeHeading']);
    expect(repo.away).toBeNull();
    writeFileSync(join(src, 'many.rb'), 'def one_a\ndef two_b\ndef three_c\n');
    expect(sampledNames(src, ['many.rb', 'résumé.md'], 2)).toEqual(['one_a', 'two_b']);
  });

  it('returns to the commit it started on, and goes back along first-parent history', async () => {
    using scratch = new Scratch('soak-switch');
    const src = join(scratch.dir, 'src');
    mkdirSync(src);
    const git = fixtureGit(src);
    git('init', '-q', '-b', 'main');
    writeFileSync(join(src, 'a.rb'), 'def root_def\nend\n');
    git('add', '.');
    git('commit', '-qm', 'root');
    const root = git('rev-parse', 'HEAD');
    git('checkout', '-qb', 'side');
    writeFileSync(join(src, 'b.rb'), 'def side_def\nend\n');
    git('add', '.');
    git('commit', '-qm', 'side');
    git('checkout', '-q', 'main');
    writeFileSync(join(src, 'c.rb'), 'def main_def\nend\n');
    git('add', '.');
    git('commit', '-qm', 'main');
    git('merge', '-q', '--no-ff', '-m', 'merge', 'side');
    git('branch', '-qD', 'side');
    const tip = git('rev-parse', 'HEAD');
    // Four commits, two first-parent steps; the source sits detached on its tip.
    git('checkout', '-q', '--detach', tip);
    const s = join(scratch.dir, 's');
    mkdirSync(s);
    const repo = await cloneRepo(src, s, 0);
    expect(repo.home).toBe(tip);
    expect(repo.away).toBe(root);
    expect(await switchBranch(s, repo, true)).toEqual({ changedFiles: 2 });
    expect(existsSync(join(repo.root, 'c.rb'))).toBe(false);
    await switchBranch(s, repo, false);
    expect(fixtureGit(repo.root)('rev-parse', 'HEAD')).toBe(tip);
    expect(existsSync(join(repo.root, 'c.rb'))).toBe(true);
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
    expect(awayRef(head, branches, [head, 'p1'])).toBe('origin/feature');
  });

  it('goes back along first-parent history when no branch differs, and nowhere with one commit', () => {
    const history = Array.from({ length: 30 }, (_, i) => `c${i}`);
    expect(awayRef('c0', [{ ref: 'origin/main', sha: 'c0' }], history)).toBe('c20');
    expect(awayRef('c0', [], history.slice(0, 3))).toBe('c2');
    expect(awayRef('c0', [], ['c0'])).toBeNull();
  });
});
