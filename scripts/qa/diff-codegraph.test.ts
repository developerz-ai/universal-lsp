import { expect, test } from 'bun:test';
import { mkdirSync } from 'node:fs';
import { join } from 'node:path';

import { targetCommit } from './diff-codegraph.ts';
import { Scratch } from './lib/paths.ts';

test('infers HEAD at the target worktree root, not for an untracked fixture under it', async () => {
  using scratch = new Scratch('diff-identity');
  const root = scratch.dir;
  const git = (...args: string[]) => {
    const result = Bun.spawnSync(['git', '-C', root, ...args]);
    expect(result.exitCode).toBe(0);
    return result.stdout.toString().trim();
  };
  git('init', '-q');
  git(
    '-c',
    'user.name=QA',
    '-c',
    'user.email=qa@example.com',
    '-c',
    'commit.gpgSign=false',
    '-c',
    `core.hooksPath=${join(root, 'no-hooks')}`,
    'commit',
    '--allow-empty',
    '-qm',
    'fixture',
  );
  const nested = join(root, 'sample');
  mkdirSync(nested);
  const target = { name: 'sample', pin: 'local', root: nested };
  const revision = git('rev-parse', 'HEAD');
  expect(await targetCommit(target)).toBeNull();
  expect(await targetCommit({ ...target, root })).toBe(revision);
  expect(await targetCommit({ ...target, revision })).toBe(revision);
});
