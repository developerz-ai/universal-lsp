import { afterAll, beforeAll, describe, expect, it } from 'bun:test';
import { rmSync } from 'node:fs';

import { run } from './cmd.ts';
import { type Fixture, fixture } from './fixture.ts';
import {
  changedFiles,
  filesBetween,
  mainCheckout,
  mergedTree,
  trackedFiles,
  UNKNOWN_BASE,
  workingTreeFiles,
} from './git.ts';

/**
 * git C-quotes a path with a non-ASCII byte unless asked for NUL-delimited
 * output: `"engine/src/caf\303\251.cpp"`. A quoted path matches no prefix and no
 * extension, so the file drops out of every selection without an error.
 */
const ODD = 'engine/src/café.cpp';
const SPACED = 'engine/src/new file.cpp';
let repo: Fixture;
const git = async (...args: string[]) => {
  const res = await run(
    ['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', ...args],
    repo.root,
  );
  if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
};

beforeAll(async () => {
  repo = await fixture({ 'README.md': 'base\n' });
  await git('init', '-q', '-b', 'main');
  await git('add', '-A');
  await git('commit', '-q', '-m', 'base');
  await git('branch', 'base');
  await Bun.write(`${repo.root}/${ODD}`, 'int x;\n');
  await Bun.write(`${repo.root}/${SPACED}`, 'int y;\n');
  await git('mv', 'README.md', 'READ.md');
  await git('add', ODD);
  await git('commit', '-q', '-m', 'odd');
});
afterAll(() => repo.dispose());

describe('git path listings', () => {
  it('workingTreeFiles returns tracked and untracked paths verbatim', async () => {
    expect(await workingTreeFiles(repo.root)).toEqual(['READ.md', ODD, SPACED].sort());
  });

  it('changedFiles returns a non-ASCII path verbatim', async () => {
    expect(await changedFiles('base', repo.root)).toEqual(expect.arrayContaining([ODD, SPACED]));
  });

  it('changedFiles reports both sides of a rename', async () => {
    // The old path is the one unchanged files still include.
    const changed = await changedFiles('base', repo.root);
    expect(changed).toContain('README.md');
    expect(changed).toContain('READ.md');
  });

  // An empty list reads as "nothing changed", and the gate is then green over what it never looked at.
  it('changedFiles does not take a git that fails half way for a clean checkout', async () => {
    const index = `${repo.root}/.git/index`;
    const kept = await Bun.file(index).bytes();
    await Bun.write(`${repo.root}/engine/src/unsaved.cpp`, 'int z;\n');
    try {
      await Bun.write(index, 'no index');
      const broken = await run(['git', 'diff', '--name-only', 'HEAD'], repo.root);
      expect(broken.code).not.toBe(0);
      // What the commits say needs no index, so that much of the answer would be there.
      const commits = await run(['git', 'diff', '--name-only', 'base...'], repo.root);
      expect(commits.code).toBe(0);
      expect(await changedFiles('base', repo.root)).toEqual([UNKNOWN_BASE]);
      await expect(trackedFiles([], repo.root)).rejects.toThrow('git ls-files exited 128');
    } finally {
      await Bun.write(index, kept);
      rmSync(`${repo.root}/engine/src/unsaved.cpp`);
    }
  });

  it('trackedFiles returns a non-ASCII path verbatim, and no untracked one', async () => {
    expect(await trackedFiles([], repo.root)).toEqual(['READ.md', ODD].sort());
    expect(await trackedFiles(['*.cpp'], repo.root)).toEqual([ODD]);
  });

  it('filesBetween names what differs between two trees, and says when git cannot', async () => {
    const both = ['README.md', 'READ.md', ODD, SPACED];
    expect(await filesBetween('base', 'main', repo.root)).toEqual(
      expect.arrayContaining(['README.md', 'READ.md', ODD]),
    );
    expect(both).toEqual(expect.arrayContaining(await filesBetween('base', 'main', repo.root)));
    expect(await filesBetween('main', 'main', repo.root)).toEqual([]);
    expect(await filesBetween('no-such-tree', 'main', repo.root)).toEqual([UNKNOWN_BASE]);
  });
});

describe('the tree a merge gives', () => {
  const text = async (...args: string[]) => (await run(['git', ...args], repo.root)).stdout.trim();
  const commitOn = async (branch: string, file: string, content: string) => {
    await git('switch', '-q', '-c', branch, 'base');
    await Bun.write(`${repo.root}/${file}`, content);
    await git('add', file);
    await git('commit', '-q', '-m', branch);
  };

  it('is the one the merge commit has, and none when the two conflict', async () => {
    await commitOn('one', 'one.txt', '1\n');
    await commitOn('two', 'two.txt', '2\n');
    await commitOn('clash', 'one.txt', 'other\n');
    const tree = await mergedTree('one', 'two', repo.root);
    await git('switch', '-q', 'one');
    await git('merge', '-q', '--no-ff', '-m', 'merge', 'two');
    expect(tree).toBe(await text('rev-parse', 'HEAD^{tree}'));
    expect(await filesBetween(tree ?? '', 'HEAD', repo.root)).toEqual([]);
    expect(await mergedTree('one', 'clash', repo.root)).toBeUndefined();
    expect(await mergedTree('one', 'no-such-commit', repo.root)).toBeUndefined();
  });
});

it('mainCheckout finds the one a worktree is of, or takes its own where there is none', async () => {
  const fx = await fixture({ 'main/.git/HEAD': '' });
  const [main, two] = [`${fx.root}/main`, `${fx.root}/main/.claude/worktrees/two`];
  expect(mainCheckout(main)).toBe(main);
  for (const [link, from] of [
    [`${main}/.git/worktrees/two`, main],
    ['../../../.git/worktrees/two', main], // worktree.useRelativePaths
    [`${main}/.git/modules/two`, two], // a submodule
  ] as const) {
    await Bun.write(`${two}/.git`, `gitdir: ${link}\n`);
    expect({ link, from: mainCheckout(two) }).toEqual({ link, from });
  }
  fx.dispose();
});
