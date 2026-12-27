import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { existsSync, realpathSync, rmSync } from 'node:fs';

import { inspectBranches } from './branches.ts';
import { run } from './cmd.ts';
import { scratchDir } from './scratch.ts';
import { inspectWorktrees, type MergedPr, removeStale } from './worktrees.ts';

// A hang guard, not a speed check: these start real processes.
setDefaultTimeout(60_000);

/** A large work: `whole` takes in the workstreams `wip-a` and `wip-b`, and goes to main squashed. */
let root: string;
const at = (name: string) => `${root}/.claude/worktrees/${name}`;
const git = async (dir: string, ...args: string[]) => {
  const res = await run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', ...args], dir);
  if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
  return res.stdout.trim();
};
const save = async (dir: string, files: Record<string, string>) => {
  for (const [path, text] of Object.entries(files)) await Bun.write(`${dir}/${path}`, text);
  await git(dir, 'add', '-A');
  await git(dir, 'commit', '-qm', Object.keys(files).join(' '));
};
const lines = (...own: string[]) =>
  `${['one', 'two', 'three', ...own, 'four', 'five'].join('\n')}\n`;

beforeEach(async () => {
  root = realpathSync(scratchDir('ulsp-landed-').dir);
  await git(root, 'init', '-q', '-b', 'main');
  await save(root, { '.gitignore': '/.claude/\n', shared: lines() });
  for (const name of ['whole', 'wip-a', 'wip-b'])
    await git(root, 'worktree', 'add', '-q', '-b', name, at(name));
  await save(at('wip-a'), { a: 'work of a\n', shared: lines('a was here') });
  await save(at('wip-b'), { b: 'work of b\n' });
  for (const name of ['wip-a', 'wip-b']) await git(at('whole'), 'merge', '-q', '--no-ff', name);
});
afterEach(() => rmSync(root, { recursive: true, force: true }));

/** Squash-merges `whole`; the pull request as GitHub lists it. */
async function land(): Promise<MergedPr[]> {
  const headRefOid = await git(at('whole'), 'rev-parse', 'HEAD');
  await git(root, 'merge', '-q', '--squash', 'whole');
  await git(root, 'commit', '-qm', 'whole');
  await git(root, 'update-ref', 'refs/remotes/origin/main', 'HEAD');
  const mergeCommit = { oid: await git(root, 'rev-parse', 'HEAD') };
  return [{ number: 9, headRefName: 'whole', headRefOid, mergeCommit }];
}
const verdicts = async (prs: MergedPr[]) =>
  Object.fromEntries(
    (await inspectWorktrees(root, prs)).map(({ worktree, verdict }) => [worktree.branch, verdict]),
  );

describe('a workstream of a merged pull request', () => {
  it('goes aside when its work landed, though others went on in the same lines', async () => {
    await save(at('whole'), { shared: lines('a was here, and the review after it') });
    const { whole, 'wip-a': a, 'wip-b': b } = await verdicts(await land());
    for (const verdict of [whole, a, b])
      expect(verdict).toMatchObject({ removable: true, why: expect.stringContaining('PR #9') });
  });

  it('stays, and is named, when it was reverted before the merge', async () => {
    const merge = await git(at('whole'), 'rev-parse', 'HEAD^');
    await git(at('whole'), 'revert', '--no-edit', '-m', '1', merge);
    // One of its files goes on without it.
    await save(at('whole'), { shared: `zero\n${lines()}` });
    const prs = await land();
    const judged = await inspectWorktrees(root, prs);
    const { 'wip-a': a, 'wip-b': b } = await verdicts(prs);
    expect(a).toMatchObject({ stale: true, removable: false });
    expect(JSON.stringify(a)).toContain('merged as PR #9, without what it did to a, shared');
    expect(b).toMatchObject({ removable: true });

    const moved = await removeStale(root, judged, prs);
    expect(moved.map(({ path, removed }) => [path, removed]).sort()).toEqual([
      [at('whole'), true],
      [at('wip-a'), false],
      [at('wip-b'), true],
    ]);
    expect(existsSync(`${at('wip-a')}/a`)).toBe(true);
    // Its branch, once no worktree holds it, is the only place that has the work.
    await git(root, 'worktree', 'remove', at('wip-a'));
    const { branches } = await inspectBranches(root, prs);
    const { verdict } = branches.find(({ branch }) => branch.name === 'wip-a') ?? {};
    expect(verdict).toMatchObject({ stale: true, why: expect.stringContaining('without what it') });
  });
});
