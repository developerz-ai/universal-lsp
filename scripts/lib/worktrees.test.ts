import { describe, expect, it } from 'bun:test';
import { existsSync, mkdtempSync, realpathSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from './cmd.ts';
import {
  inspectWorktrees,
  judge,
  keptIgnored,
  parseWorktrees,
  removeStale,
  type Worktree,
  type WorktreeFacts,
} from './worktrees.ts';

const PORCELAIN = [
  'worktree /repo',
  'HEAD d44b49b9a5d987b1cad5ccdb3d448b06b44f7633',
  'branch refs/heads/main',
  '',
  'worktree /repo/.claude/worktrees/agent-a',
  'HEAD 59467ba678fbd5e0528f8ca835e89fc4f1f54fad',
  'branch refs/heads/feat/parsing',
  'locked claude agent agent-a (pid 405381 start 2254014)',
  '',
  'worktree /repo/.claude/worktrees/agent-b',
  'HEAD f1697e72d86f6c31ebefe2327deb2ed148cc15e7',
  'detached',
  '',
  'worktree /repo/.claude/worktrees/agent c',
  'HEAD 5a5c9338a0a530e34a4745f5fd234732e5cf417e',
  'branch refs/heads/fix/x',
  'locked',
  '',
].join('\n');

describe('parseWorktrees', () => {
  it('reads path, head, branch and lock from the porcelain blocks', () => {
    expect(parseWorktrees(PORCELAIN)).toEqual([
      {
        path: '/repo',
        head: 'd44b49b9a5d987b1cad5ccdb3d448b06b44f7633',
        branch: 'main',
        locked: null,
      },
      {
        path: '/repo/.claude/worktrees/agent-a',
        head: '59467ba678fbd5e0528f8ca835e89fc4f1f54fad',
        branch: 'feat/parsing',
        locked: 'claude agent agent-a (pid 405381 start 2254014)',
      },
      {
        path: '/repo/.claude/worktrees/agent-b',
        head: 'f1697e72d86f6c31ebefe2327deb2ed148cc15e7',
        branch: null,
        locked: null,
      },
      // A path with a space, and a lock with no reason: still locked.
      {
        path: '/repo/.claude/worktrees/agent c',
        head: '5a5c9338a0a530e34a4745f5fd234732e5cf417e',
        branch: 'fix/x',
        locked: '',
      },
    ]);
  });

  it('returns nothing for empty output', () => {
    expect(parseWorktrees('')).toEqual([]);
  });
});

describe('judge', () => {
  const wt: Worktree = {
    path: '/repo/.claude/worktrees/a',
    head: 'abcdef0123',
    branch: 'feat/x',
    locked: null,
  };
  const facts: WorktreeFacts = {
    current: false,
    merged: false,
    upstreamGone: false,
    dirty: false,
    ignored: [],
  };

  it('a live branch is not stale', () => {
    expect(judge(wt, facts)).toEqual({ stale: false });
  });

  it('merged and clean is stale and removable', () => {
    expect(judge(wt, { ...facts, merged: true })).toEqual({
      stale: true,
      why: 'feat/x is merged into origin/main',
      removable: true,
    });
  });

  it('merged but dirty is never removable — the files exist nowhere else', () => {
    const verdict = judge(wt, { ...facts, merged: true, dirty: true });
    expect(verdict).toMatchObject({ stale: true, removable: false });
    expect(verdict.stale && !verdict.removable && verdict.blocker).toContain('uncommitted');
  });

  it('merged and clean but holding ignored files is not removable, and names them', () => {
    const verdict = judge(wt, { ...facts, merged: true, ignored: ['.env', 'notes.local.md'] });
    expect(verdict).toMatchObject({ stale: true, removable: false });
    expect(verdict.stale && !verdict.removable && verdict.blocker).toContain(
      '.env, notes.local.md',
    );
  });

  it('upstream gone but unmerged is stale, not removable, and names the command', () => {
    const verdict = judge(wt, { ...facts, upstreamGone: true });
    expect(verdict).toMatchObject({
      stale: true,
      why: 'upstream of feat/x is gone',
      removable: false,
    });
    expect(verdict.stale && !verdict.removable && verdict.blocker).toContain(
      'git worktree remove /repo/.claude/worktrees/a',
    );
  });

  it('a locked worktree has a live owner: never stale, even merged and clean', () => {
    expect(judge({ ...wt, locked: '' }, { ...facts, merged: true })).toEqual({ stale: false });
  });

  it('the worktree this process runs in is never stale', () => {
    expect(judge(wt, { ...facts, current: true, merged: true })).toEqual({ stale: false });
  });

  it('names a detached worktree by its commit', () => {
    const verdict = judge({ ...wt, branch: null }, { ...facts, merged: true });
    expect(verdict.stale && verdict.why).toBe('detached abcdef0 is merged into origin/main');
  });
});

describe('keptIgnored', () => {
  it('keeps ignored paths that are not build output and drops the disposable ones', () => {
    const porcelain = [
      ' M engine/src/a.cpp',
      '?? untracked.txt',
      '!! .cache/',
      '!! .claude/settings.local.json',
      '!! .env',
      '!! build/',
      '!! build-old/',
      '!! compile_commands.json',
      '!! docs/compile_commands.json',
      '!! node_modules/',
      '!! notes/build/',
      '',
    ].join('\n');
    expect(keptIgnored(porcelain)).toEqual([
      '.claude/settings.local.json',
      '.env',
      'docs/compile_commands.json',
      'notes/build/',
    ]);
  });
});

describe('inspectWorktrees + removeStale, against a real repository', () => {
  it('removes the merged clean worktree and keeps the dirty, unmerged and outside ones', async () => {
    const root = realpathSync(mkdtempSync(join(tmpdir(), 'ulsp-worktrees-')));
    const git = async (...args: string[]) => {
      const res = await run(
        ['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', ...args],
        root,
      );
      if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
    };
    const agents = `${root}/.claude/worktrees`;
    try {
      await git('init', '--quiet', '--initial-branch=main');
      await Bun.write(`${root}/.gitignore`, '/build/\n*.local\n');
      await git('add', '.gitignore');
      await git('commit', '--quiet', '-m', 'base');
      await git('update-ref', 'refs/remotes/origin/main', 'HEAD');
      await git('worktree', 'add', '--quiet', '-b', 'merged', `${agents}/merged`);
      // Ignored build output is disposable and must not block the removal.
      await Bun.write(`${agents}/merged/build/dev/a.o`, 'rebuildable\n');
      // Ignored but authored: git would delete it without asking.
      await git('worktree', 'add', '--quiet', '-b', 'noted', `${agents}/noted`);
      await Bun.write(`${agents}/noted/notes.local`, 'the only copy\n');
      await git('worktree', 'add', '--quiet', '-b', 'dirty', `${agents}/dirty`);
      await Bun.write(`${agents}/dirty/notes.txt`, 'not committed anywhere\n');
      await git('worktree', 'add', '--quiet', '-b', 'live', `${agents}/live`);
      await git(
        '-C',
        `${agents}/live`,
        'commit',
        '--quiet',
        '--allow-empty',
        '-m',
        'unmerged work',
      );
      await git('worktree', 'add', '--quiet', '-b', 'held', `${agents}/held`);
      await git('worktree', 'lock', `${agents}/held`);
      // Merged and clean, but not an agent worktree: out of scope, never touched.
      await git('worktree', 'add', '--quiet', '-b', 'elsewhere', `${root}/elsewhere`);

      const judged = await inspectWorktrees(root);
      expect(judged.map((j) => [j.worktree.branch, j.verdict.stale]).sort()).toEqual([
        ['dirty', true],
        ['held', false],
        ['live', false],
        ['merged', true],
        ['noted', true],
      ]);

      const removals = await removeStale(root, judged);
      expect(removals.map((r) => [r.path, r.removed, r.failed]).sort()).toEqual([
        [`${agents}/dirty`, false, false],
        [`${agents}/merged`, true, false],
        [`${agents}/noted`, false, false],
      ]);
      expect(existsSync(`${agents}/merged`)).toBe(false);
      expect(existsSync(`${agents}/dirty/notes.txt`)).toBe(true);
      expect(existsSync(`${agents}/noted/notes.local`)).toBe(true);
      expect(existsSync(`${agents}/live`)).toBe(true);
      expect(existsSync(`${agents}/held`)).toBe(true);
      expect(existsSync(`${root}/elsewhere`)).toBe(true);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});
