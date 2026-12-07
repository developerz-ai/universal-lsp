/**
 * Agent worktrees under `.claude/worktrees/` outlive their branches: the PR
 * merges, the directory and its build tree stay. This decides which are stale
 * and which of those are safe to remove — `bin/dev doctor` lists them,
 * `bin/dev doctor --fix` removes the safe ones.
 *
 * SAFE means nothing can be lost: the tree is clean, every commit on the branch
 * is already in `origin/main`, and the only ignored files are build outputs. A squash-merged branch is stale (its
 * upstream is gone) but NOT provably safe — its commits are not ancestors of
 * main — so it is reported with the command to run, never removed.
 */
import { realpathSync } from 'node:fs';

import { run } from './cmd.ts';

export interface Worktree {
  path: string;
  head: string;
  /** Short branch name; `null` when HEAD is detached. */
  branch: string | null;
  /** The lock reason (may be empty) when locked; `null` when not. */
  locked: string | null;
}

/** Parse `git worktree list --porcelain`. */
export function parseWorktrees(porcelain: string): Worktree[] {
  const worktrees: Worktree[] = [];
  for (const block of porcelain.split('\n\n')) {
    const wt: Worktree = { path: '', head: '', branch: null, locked: null };
    for (const line of block.split('\n')) {
      const space = line.indexOf(' ');
      const key = space === -1 ? line : line.slice(0, space);
      const value = space === -1 ? '' : line.slice(space + 1);
      if (key === 'worktree') wt.path = value;
      else if (key === 'HEAD') wt.head = value;
      else if (key === 'branch') wt.branch = value.replace(/^refs\/heads\//, '');
      else if (key === 'locked') wt.locked = value;
    }
    if (wt.path) worktrees.push(wt);
  }
  return worktrees;
}

export interface WorktreeFacts {
  /** This process runs inside it. */
  current: boolean;
  /** HEAD is an ancestor of `origin/main`. */
  merged: boolean;
  /** The branch tracks a remote branch that no longer exists. */
  upstreamGone: boolean;
  /** Modified or untracked files (ignored files do not count). */
  dirty: boolean;
  /** Ignored paths that are not disposable build output — see `keptIgnored`. */
  ignored: string[];
}

/** Ignored paths a rebuild or reinstall recreates; everything else was written by someone. */
const DISPOSABLE =
  /^(?:(?:build(?:-[^/]*)?|out|install|tmp|node_modules|\.cache)\/|compile_commands\.json$)/;

/**
 * The ignored paths in `git status --porcelain --ignored` output that removing
 * the worktree would lose for good: a `.env`, local settings, a notes file.
 * `git worktree remove` deletes ignored files without asking, so this is the
 * only thing standing between `--fix` and the one copy of them.
 */
export function keptIgnored(porcelain: string): string[] {
  return porcelain
    .split('\n')
    .filter((line) => line.startsWith('!! '))
    .map((line) => line.slice(3))
    .filter((path) => !DISPOSABLE.test(path));
}

export type Verdict =
  | { stale: false }
  | { stale: true; why: string; removable: true }
  | { stale: true; why: string; removable: false; blocker: string };

/**
 * A locked worktree has a live owner (the agent harness locks the ones it is
 * using) and the current one is in use by definition: neither is ever stale.
 */
export function judge(wt: Worktree, facts: WorktreeFacts): Verdict {
  if (facts.current || wt.locked !== null) return { stale: false };
  if (!facts.merged && !facts.upstreamGone) return { stale: false };

  const name = wt.branch ?? `detached ${wt.head.slice(0, 7)}`;
  const why = facts.merged ? `${name} is merged into origin/main` : `upstream of ${name} is gone`;
  if (facts.dirty) {
    return { stale: true, why, removable: false, blocker: 'it has uncommitted or untracked files' };
  }
  if (facts.ignored.length > 0) {
    return {
      stale: true,
      why,
      removable: false,
      blocker: `it has ignored files that exist nowhere else: ${facts.ignored.join(', ')}`,
    };
  }
  if (!facts.merged) {
    return {
      stale: true,
      why,
      removable: false,
      blocker:
        'its commits are not in origin/main (a squash merge looks like this) — ' +
        `check, then: git worktree remove ${wt.path}`,
    };
  }
  return { stale: true, why, removable: true };
}

export interface Judged {
  worktree: Worktree;
  verdict: Verdict;
}

/** Every worktree under `<main checkout>/.claude/worktrees/`, judged. */
export async function inspectWorktrees(repoRoot: string): Promise<Judged[]> {
  const git = (...args: string[]) => run(['git', ...args], repoRoot);
  // The first entry is the main checkout, wherever this process runs from.
  const all = parseWorktrees((await git('worktree', 'list', '--porcelain')).stdout);
  const prefix = `${all[0]?.path}/.claude/worktrees/`;
  const here = realpathSync(repoRoot);

  const judged: Judged[] = [];
  for (const worktree of all.filter((wt) => wt.path.startsWith(prefix))) {
    const track = worktree.branch
      ? (await git('for-each-ref', '--format=%(upstream:track)', `refs/heads/${worktree.branch}`))
          .stdout
      : '';
    const status = (await git('-C', worktree.path, 'status', '--porcelain', '--ignored')).stdout;
    const facts: WorktreeFacts = {
      current: worktree.path === here,
      merged: (await git('merge-base', '--is-ancestor', worktree.head, 'origin/main')).code === 0,
      upstreamGone: track.includes('gone'),
      dirty: status.split('\n').some((line) => line !== '' && !line.startsWith('!! ')),
      ignored: keptIgnored(status),
    };
    judged.push({ worktree, verdict: judge(worktree, facts) });
  }
  return judged;
}

export interface Removal {
  path: string;
  removed: boolean;
  /** Why it was removed, why it was kept, or what git said when the removal failed. */
  note: string;
  /** `git worktree remove` itself failed — a defect to report, not a refusal. */
  failed: boolean;
}

/** Remove the stale worktrees that are removable; report every stale one. */
export async function removeStale(repoRoot: string, judged: Judged[]): Promise<Removal[]> {
  const removals: Removal[] = [];
  for (const { worktree, verdict } of judged) {
    if (!verdict.stale) continue;
    if (!verdict.removable) {
      removals.push({ path: worktree.path, removed: false, note: verdict.blocker, failed: false });
      continue;
    }
    // No --force: git itself refuses if the tree turned dirty since it was judged.
    // It does NOT refuse for ignored files — `facts.ignored` is the check for those.
    const res = await run(['git', 'worktree', 'remove', worktree.path], repoRoot);
    removals.push(
      res.code === 0
        ? { path: worktree.path, removed: true, note: verdict.why, failed: false }
        : {
            path: worktree.path,
            removed: false,
            note: `git worktree remove exited ${res.code}: ${res.stderr.trim()}`,
            failed: true,
          },
    );
  }
  return removals;
}
