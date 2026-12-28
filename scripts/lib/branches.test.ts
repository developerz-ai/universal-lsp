import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { realpathSync, rmSync } from 'node:fs';

import { inspectBranches, judgeBranch } from './branches.ts';
import { run } from './cmd.ts';
import { scratchDir } from './scratch.ts';

// A hang guard, not a speed check: these start real processes, and 5 s is not enough
// for them on a machine with a build in every core.
setDefaultTimeout(60_000);

describe('judgeBranch', () => {
  const branch = { name: 'feat/x', head: 'abc1234def', upstreamGone: false, checkedOut: false };
  const none = { merged: false, mergedPr: null, partOfPr: null };

  it('a live branch, main, and a checked-out branch are never stale', () => {
    expect(judgeBranch(branch, none)).toEqual({ stale: false });
    expect(judgeBranch({ ...branch, name: 'main' }, { ...none, merged: true })).toEqual({
      stale: false,
    });
    expect(judgeBranch({ ...branch, checkedOut: true }, { ...none, merged: true })).toEqual({
      stale: false,
    });
  });

  it('reports ancestry and exact PR merge proof', () => {
    expect(judgeBranch(branch, { ...none, merged: true })).toEqual({
      stale: true,
      why: 'feat/x is merged into origin/main',
    });
    expect(judgeBranch(branch, { ...none, mergedPr: 9 })).toEqual({
      stale: true,
      why: 'feat/x merged as PR #9',
    });
    expect(judgeBranch(branch, { ...none, partOfPr: 9 })).toEqual({
      stale: true,
      why: 'feat/x is part of merged PR #9; review its commits',
    });
  });

  it('upstream gone with unmerged commits: reported for manual review', () => {
    const v = judgeBranch({ ...branch, upstreamGone: true }, none);
    expect(v).toEqual({ stale: true, why: 'upstream of feat/x is gone; review its commits' });
  });
});

describe('merge proof comes from the remote-tracking ref only', () => {
  async function repo() {
    const root = realpathSync(scratchDir('ulsp-branch-proof-').dir);
    const git = async (...args: string[]) => {
      const res = await run(
        ['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', ...args],
        root,
      );
      if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
      return res.stdout.trim();
    };
    await git('init', '--quiet', '--initial-branch=main');
    await git('commit', '--quiet', '--allow-empty', '-m', 'base');
    return { root, git };
  }

  it('keeps a checked-out branch distinct from the same-named tag', async () => {
    const { root, git } = await repo();
    try {
      await git('update-ref', 'refs/remotes/origin/main', 'HEAD');
      await git('checkout', '--quiet', '-b', 'topic');
      await git('update-ref', 'refs/tags/topic', 'HEAD');
      const { branches } = await inspectBranches(root);
      expect(branches.find((j) => j.branch.name === 'topic')).toMatchObject({
        branch: { checkedOut: true },
        verdict: { stale: false },
      });
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  // A local tag named origin/main must not authorize deleting unmerged work.
  it('ignores a local ref that shadows origin/main', async () => {
    const { root, git } = await repo();
    try {
      await git('update-ref', 'refs/remotes/origin/main', 'HEAD');
      await git('checkout', '--quiet', '-b', 'feat');
      await git('commit', '--quiet', '--allow-empty', '-m', 'unpushed');
      await git('update-ref', 'refs/tags/origin/main', 'feat');
      await git('checkout', '--quiet', 'main');
      const { branches } = await inspectBranches(root);
      expect(branches.find((j) => j.branch.name === 'feat')?.verdict.stale).toBe(false);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  // With the real ref missing, git's lookup rules would find a tag spelled
  // refs/tags/refs/remotes/origin/main: only the exact ref counts.
  it('never resolves the proof ref through a look-alike tag', async () => {
    const { root, git } = await repo();
    try {
      await git('checkout', '--quiet', '-b', 'feat');
      await git('commit', '--quiet', '--allow-empty', '-m', 'unpushed');
      await git('update-ref', 'refs/tags/refs/remotes/origin/main', 'feat');
      await git('checkout', '--quiet', 'main');
      const { branches, problem } = await inspectBranches(root);
      expect(problem).toContain('does not exist');
      expect(branches.find((j) => j.branch.name === 'feat')?.verdict.stale).toBe(false);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  // A single-branch clone has no origin/main: no proof, but the doctor goes on.
  it('without origin/main reports the proof missing instead of failing', async () => {
    const { root, git } = await repo();
    try {
      await git('branch', 'feat');
      const { branches, problem } = await inspectBranches(root);
      expect(problem).toContain('refs/remotes/origin/main');
      expect(branches.every((j) => !j.verdict.stale)).toBe(true);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});

describe('inspectBranches against a real repository', () => {
  it('reports eligible branches and leaves their refs and reflogs intact', async () => {
    const root = realpathSync(scratchDir('ulsp-branches-').dir);
    const git = async (...args: string[]) => {
      const res = await run(
        ['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', ...args],
        root,
      );
      if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
      return res.stdout.trim();
    };
    try {
      await git('init', '--quiet', '--initial-branch=main');
      await git('commit', '--quiet', '--allow-empty', '-m', 'base');
      await git('branch', 'merged');
      await git('worktree', 'add', '--quiet', '-b', 'busy', `${root}/agent\nname`);
      for (const name of ['squashed', 'moved-on', 'live']) {
        await git('checkout', '--quiet', '-b', name, 'main');
        await git('commit', '--quiet', '--allow-empty', '-m', name);
      }
      const headRefOid = await git('rev-parse', 'squashed');
      const oldHead = await git('rev-parse', 'moved-on');
      await git('checkout', '--quiet', 'moved-on');
      await git('commit', '--quiet', '--allow-empty', '-m', 'after the merge');
      await git('checkout', '--quiet', 'main');
      await git('commit', '--quiet', '--allow-empty', '-m', 'squash on main');
      const oid = await git('rev-parse', 'HEAD');
      const prs = [
        { number: 3, headRefName: 'squashed', headRefOid, mergeCommit: { oid } },
        { number: 4, headRefName: 'moved-on', headRefOid: oldHead, mergeCommit: { oid } },
      ];
      await git('update-ref', 'refs/remotes/origin/main', oid);
      const refs = await git('show-ref', '--heads');
      const reflog = await git('reflog', 'show', 'squashed');
      const { branches } = await inspectBranches(root, prs);
      expect(branches.map((j) => [j.branch.name, j.verdict.stale]).sort()).toEqual([
        ['busy', false],
        ['live', false],
        ['main', false],
        ['merged', true],
        ['moved-on', false],
        ['squashed', true],
      ]);
      expect(await git('show-ref', '--heads')).toBe(refs);
      expect(await git('reflog', 'show', 'squashed')).toBe(reflog);

      await git('update-ref', 'refs/remotes/origin/main', 'HEAD^');
      const reset = await inspectBranches(root, prs);
      expect(reset.branches.find(({ branch }) => branch.name === 'squashed')?.verdict).toEqual({
        stale: false,
      });
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});
