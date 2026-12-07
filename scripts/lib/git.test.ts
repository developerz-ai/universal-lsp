import { afterAll, beforeAll, describe, expect, it } from 'bun:test';

import { run } from './cmd.ts';
import { type Fixture, fixture } from './fixture.ts';
import { changedFiles, workingTreeFiles } from './git.ts';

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
});
