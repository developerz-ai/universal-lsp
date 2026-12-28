import { expect, it, setDefaultTimeout } from 'bun:test';
import { existsSync, realpathSync } from 'node:fs';

import { run } from './cmd.ts';
import { scratchDir } from './scratch.ts';
import { inspectWorktrees, removeStale } from './worktrees.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

it('a worktree that was just made is no merged one: its agent has not committed yet', async () => {
  using scratch = scratchDir('ulsp-worktrees-');
  const root = realpathSync(scratch.dir);
  const at = (days: number) => `@${Math.floor(Date.now() / 1000) - days * 86400} +0000`;
  const git = async (days: number, ...args: string[]) => {
    const env = { ...process.env, GIT_COMMITTER_DATE: at(days) };
    const who = ['-c', 'user.name=t', '-c', 'user.email=t@example.invalid'];
    const res = await run(['git', ...who, ...args], root, env);
    if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
  };
  await git(90, 'init', '--quiet', '--initial-branch=main');
  await git(90, 'commit', '--quiet', '--allow-empty', '-m', 'base');
  await git(90, 'update-ref', 'refs/remotes/origin/main', 'HEAD');
  const agents = `${root}/.claude/worktrees`;
  for (const [name, days] of [
    ['now', 0],
    ['this-week', 6],
    ['forgotten', 8],
  ] as const)
    await git(days, 'worktree', 'add', '--quiet', '-b', name, `${agents}/${name}`);
  await git(1, 'worktree', 'add', '--quiet', '--detach', `${agents}/detached`);

  const judged = await inspectWorktrees(root);
  expect(judged.filter(({ verdict }) => verdict.stale).map((j) => j.worktree.branch)).toEqual([
    'forgotten',
  ]);
  await removeStale(root, judged);
  expect(['now', 'this-week', 'detached'].filter((n) => !existsSync(`${agents}/${n}`))).toEqual([]);
  expect(existsSync(`${agents}/forgotten`)).toBe(false);
});
