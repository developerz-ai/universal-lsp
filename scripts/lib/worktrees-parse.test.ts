import { describe, expect, it } from 'bun:test';

import { parseWorktrees } from './worktrees.ts';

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
  'worktree /repo/.claude/worktrees/agent\nc',
  'HEAD 5a5c9338a0a530e34a4745f5fd234732e5cf417e',
  'branch refs/heads/fix/x',
  'locked',
  '',
].join('\0');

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
        path: '/repo/.claude/worktrees/agent\nc',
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
