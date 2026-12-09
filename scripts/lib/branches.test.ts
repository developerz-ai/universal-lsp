import { describe, expect, it } from 'bun:test';
import { mkdirSync, mkdtempSync, realpathSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { deleteBranchAt, inspectBranches, judgeBranch, pruneBranches } from './branches.ts';
import { run } from './cmd.ts';

describe('deleteBranchAt', () => {
  async function repo() {
    const root = realpathSync(mkdtempSync(join(tmpdir(), 'ulsp-branch-cas-')));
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

  // The tip doctor approved is the only tip it may delete: a commit added in
  // between (another worktree advancing the branch) keeps the branch.
  it('deletes only at the approved commit', async () => {
    const { root, git } = await repo();
    try {
      await git('branch', 'feat');
      const approved = await git('rev-parse', 'feat');
      await git('checkout', '--quiet', 'feat');
      await git('commit', '--quiet', '--allow-empty', '-m', 'new work');
      await git('checkout', '--quiet', 'main');
      expect((await deleteBranchAt(root, 'feat', approved)).deleted).toBe(false);
      expect(await git('branch', '--list', 'feat')).toContain('feat');
      const moved = await git('rev-parse', 'feat');
      expect((await deleteBranchAt(root, 'feat', moved)).deleted).toBe(true);
      expect(await git('branch', '--list', 'feat')).toBe('');
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('never deletes a branch checked out in a worktree', async () => {
    const { root, git } = await repo();
    try {
      await git('worktree', 'add', '--quiet', '-b', 'busy', `${root}/wt`);
      const res = await deleteBranchAt(root, 'busy', await git('rev-parse', 'busy'));
      expect(res.deleted).toBe(false);
      expect(res.why).toContain('checked out');
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  // The race doctor cannot lock out: a worktree checks the branch out right as
  // the ref goes. The ref comes back at the same commit, so nothing is lost.
  // The race doctor cannot lock out, driven through deleteBranchAt itself: a
  // worktree checks the branch out after the first check, before the delete.
  it('restores a branch a worktree checked out while it was being deleted', async () => {
    const { root, git } = await repo();
    try {
      await git('branch', 'raced');
      const tip = await git('rev-parse', 'raced');
      const res = await deleteBranchAt(root, 'raced', tip, {
        beforeDelete: async () => {
          await git('worktree', 'add', '--quiet', `${root}/wt`, 'raced');
        },
      });
      expect(res).toMatchObject({ deleted: false });
      expect(res.why).toContain('restored');
      expect(await git('rev-parse', 'raced')).toBe(tip);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  // A symbolic ref is never deleted through: `alias -> main` must leave main.
  it('never deletes the target of a symbolic branch', async () => {
    const { root, git } = await repo();
    try {
      await git('symbolic-ref', 'refs/heads/alias', 'refs/heads/main');
      const tip = await git('rev-parse', 'main');
      const res = await deleteBranchAt(root, 'alias', tip);
      expect(res.deleted).toBe(false);
      expect(await git('rev-parse', '--verify', 'refs/heads/main')).toBe(tip);
      const { branches } = await inspectBranches(root);
      expect(branches.find((j) => j.branch.name === 'alias')?.verdict.stale).toBe(false);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  // A rebase stopped on a conflict detaches its worktree; the branch it is
  // rewriting is still in use.
  // A paused `rebase --update-refs` will move other branches too; it lists them.
  it('never deletes a branch a paused rebase will update', async () => {
    const { root, git } = await repo();
    try {
      await git('branch', 'stacked');
      const tip = await git('rev-parse', 'stacked');
      const dir = (await git('rev-parse', '--absolute-git-dir')).trim();
      mkdirSync(`${dir}/rebase-merge`, { recursive: true });
      await Bun.write(`${dir}/rebase-merge/head-name`, 'refs/heads/other\n');
      await Bun.write(`${dir}/rebase-merge/update-refs`, `refs/heads/stacked\n${tip}\n${tip}\n`);
      const res = await deleteBranchAt(root, 'stacked', tip);
      expect(res.deleted).toBe(false);
      expect(res.why).toContain('rebase');
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  // Commits only the branch's reflog still reaches would become garbage with it.
  it('keeps reflog-only commits under a recovery ref before deleting', async () => {
    const { root, git } = await repo();
    try {
      await git('checkout', '--quiet', '-b', 'topic');
      const merged = await git('rev-parse', 'HEAD');
      await git('commit', '--quiet', '--allow-empty', '-m', 'later local work');
      const later = await git('rev-parse', 'HEAD');
      await git('reset', '--quiet', '--hard', merged);
      await git('checkout', '--quiet', 'main');
      const res = await deleteBranchAt(root, 'topic', merged);
      expect(res.deleted).toBe(true);
      expect(res.why).toContain('refs/recovered/topic/');
      const kept = await git('for-each-ref', '--format=%(objectname)', 'refs/recovered/topic/');
      expect(kept.split('\n')).toContain(later);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('holds the ref lock from reading its reflog through deletion', async () => {
    const { root, git } = await repo();
    try {
      const approved = await git('rev-parse', 'HEAD');
      await git('branch', 'topic');
      const tree = await git('rev-parse', 'HEAD^{tree}');
      const later = await git('commit-tree', tree, '-p', approved, '-m', 'concurrent work');
      let refused = false;
      const res = await deleteBranchAt(root, 'topic', approved, {
        afterRecovery: async () => {
          const write = await run(['git', 'update-ref', 'refs/heads/topic', later, approved], root);
          refused = write.code !== 0 && write.stderr.includes('cannot lock ref');
          if (write.code === 0) await git('update-ref', 'refs/heads/topic', approved, later);
        },
      });
      expect(refused).toBe(true);
      expect(res.deleted).toBe(true);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  // An expired entry leaves the commit named only as the old side of a later
  // reset entry: `%H` (the new side) misses it, so both sides are read.
  it('keeps a commit only the old side of a reflog entry names', async () => {
    const { root, git } = await repo();
    try {
      await git('checkout', '--quiet', '-b', 'topic');
      const merged = await git('rev-parse', 'HEAD');
      await git('commit', '--quiet', '--allow-empty', '-m', 'later local work');
      const later = await git('rev-parse', 'HEAD');
      await git('reset', '--quiet', '--hard', merged);
      await git('checkout', '--quiet', 'main');
      const log = await git('rev-parse', '--git-path', 'logs/refs/heads/topic');
      const lines = (await Bun.file(join(root, log)).text()).trimEnd().split('\n');
      await Bun.write(join(root, log), `${lines.at(-1)}\n`); // only the reset entry survives
      const res = await deleteBranchAt(root, 'topic', merged);
      expect(res.deleted).toBe(true);
      const kept = await git('for-each-ref', '--format=%(objectname)', 'refs/recovered/topic/');
      expect(kept.split('\n')).toContain(later);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  // Only the files backend's reflog is read; elsewhere recovery is unverifiable.
  // A real reftable repo needs git >= 2.45 (CI's image has it).
  const probe = mkdtempSync(join(tmpdir(), 'ulsp-reftable-probe-'));
  const reftable =
    Bun.spawnSync(['git', 'init', '--quiet', '--ref-format=reftable', probe], { stderr: 'pipe' })
      .exitCode === 0;
  rmSync(probe, { recursive: true, force: true });
  it.skipIf(!reftable)('refuses to delete in a reftable repo', async () => {
    const root = realpathSync(mkdtempSync(join(tmpdir(), 'ulsp-branch-reftable-')));
    const git = async (...args: string[]) => {
      const res = await run(
        ['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', ...args],
        root,
      );
      if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
      return res.stdout.trim();
    };
    try {
      await git('init', '--quiet', '--initial-branch=main', '--ref-format=reftable');
      await git('commit', '--quiet', '--allow-empty', '-m', 'base');
      await git('branch', 'topic');
      const tip = await git('rev-parse', 'topic');
      const res = await deleteBranchAt(root, 'topic', tip);
      expect(res.deleted).toBe(false);
      expect(res.why).toContain('reftable');
      expect(await git('rev-parse', 'topic')).toBe(tip);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('never deletes a branch an in-progress rebase is rewriting', async () => {
    const { root, git } = await repo();
    try {
      await Bun.write(`${root}/f.txt`, 'base\n');
      await git('add', 'f.txt');
      await git('commit', '--quiet', '-m', 'f');
      await git('checkout', '--quiet', '-b', 'topic');
      await Bun.write(`${root}/f.txt`, 'topic\n');
      await git('commit', '--quiet', '-am', 'topic');
      const tip = await git('rev-parse', 'topic');
      await git('checkout', '--quiet', 'main');
      await Bun.write(`${root}/f.txt`, 'main\n');
      await git('commit', '--quiet', '-am', 'main');
      await git('checkout', '--quiet', 'topic');
      await run(
        ['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', 'rebase', 'main'],
        root,
      );
      const res = await deleteBranchAt(root, 'topic', tip);
      expect(res.deleted).toBe(false);
      expect(res.why).toContain('rebase');
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});

describe('judgeBranch', () => {
  const branch = { name: 'feat/x', head: 'abc1234def', upstreamGone: false, checkedOut: false };
  const none = { merged: false, mergedPr: null };

  it('a live branch, main, and a checked-out branch are never stale', () => {
    expect(judgeBranch(branch, none)).toEqual({ stale: false });
    expect(judgeBranch({ ...branch, name: 'main' }, { ...none, merged: true })).toEqual({
      stale: false,
    });
    expect(judgeBranch({ ...branch, checkedOut: true }, { ...none, merged: true })).toEqual({
      stale: false,
    });
  });

  it('merged into main, or exactly a merged PR head: stale and deletable', () => {
    expect(judgeBranch(branch, { ...none, merged: true })).toEqual({
      stale: true,
      removable: true,
      why: 'feat/x is merged into origin/main',
    });
    expect(judgeBranch(branch, { ...none, mergedPr: 9 })).toEqual({
      stale: true,
      removable: true,
      why: 'feat/x merged as PR #9',
    });
  });

  it('upstream gone with unmerged commits: reported for manual review', () => {
    const v = judgeBranch({ ...branch, upstreamGone: true }, none);
    expect(v).toMatchObject({ stale: true, removable: false });
    expect(v.stale && !v.removable && v.blocker).toContain('review its commits');
  });
});

describe('merge proof comes from the remote-tracking ref only', () => {
  async function repo() {
    const root = realpathSync(mkdtempSync(join(tmpdir(), 'ulsp-branch-proof-')));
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

describe('inspectBranches + pruneBranches, against a real repository', () => {
  it('deletes merged and PR-merged branches, keeps live, checked-out and moved-on ones', async () => {
    const root = realpathSync(mkdtempSync(join(tmpdir(), 'ulsp-branches-')));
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
      await git('update-ref', 'refs/remotes/origin/main', 'HEAD');
      await git('branch', 'merged');
      for (const name of ['squashed', 'moved-on', 'live']) {
        await git('checkout', '--quiet', '-b', name, 'main');
        await git('commit', '--quiet', '--allow-empty', '-m', name);
      }
      const prs = [
        { number: 3, headRefName: 'squashed', headRefOid: await git('rev-parse', 'squashed') },
        { number: 4, headRefName: 'moved-on', headRefOid: await git('rev-parse', 'moved-on') },
      ];
      await git('checkout', '--quiet', 'moved-on');
      await git('commit', '--quiet', '--allow-empty', '-m', 'after the merge');
      await git('checkout', '--quiet', 'live'); // checked out: never touched

      const { branches: judged } = await inspectBranches(root, prs);
      expect(judged.map((j) => [j.branch.name, j.verdict.stale]).sort()).toEqual([
        ['live', false],
        ['main', false],
        ['merged', true],
        ['moved-on', false],
        ['squashed', true],
      ]);
      const pruned = await pruneBranches(root, judged, prs);
      expect(pruned.map((p) => [p.name, p.removed]).sort()).toEqual([
        ['merged', true],
        ['squashed', true],
      ]);
      expect((await git('branch', '--format=%(refname:short)')).split('\n').sort()).toEqual([
        'live',
        'main',
        'moved-on',
      ]);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});
