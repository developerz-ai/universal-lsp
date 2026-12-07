/**
 * Agent worktrees under `.claude/worktrees/` outlive their branches: the PR
 * merges, the directory and its build tree stay. This decides which are stale
 * and which of those can go — `bin/dev doctor` lists them, `bin/dev doctor
 * --fix` moves the ones that can go into `QUARANTINE`.
 *
 * Moved, never deleted. `git worktree remove` deletes ignored files without
 * asking, and nothing about an ignored file — not its name, not its directory —
 * proves it is build output and not someone's only copy of a `.env` or a note.
 * A rename keeps every byte, including one written after the worktree was
 * judged, and the person who knows what the files are deletes the quarantine.
 *
 * Only a clean worktree whose every commit is already in `origin/main` goes. A
 * squash-merged branch is stale (its upstream is gone) but its commits are not
 * ancestors of main, so it is reported with the command to run and left alone.
 */
import { existsSync, mkdirSync, realpathSync, renameSync } from 'node:fs';
import { dirname } from 'node:path';

import { run } from './cmd.ts';

/** Where `--fix` moves a worktree, relative to the main checkout. Ignored by git. */
export const QUARANTINE = '.claude/worktrees-quarantine';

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
  /** Where `removeStale` moves this worktree. */
  quarantine: string;
}

/** Every worktree under `<main checkout>/.claude/worktrees/`, judged. */
export async function inspectWorktrees(repoRoot: string): Promise<Judged[]> {
  const git = (...args: string[]) => run(['git', ...args], repoRoot);
  // The first entry is the main checkout, wherever this process runs from.
  const all = parseWorktrees((await git('worktree', 'list', '--porcelain')).stdout);
  const main = all[0]?.path;
  const prefix = `${main}/.claude/worktrees/`;
  const here = realpathSync(repoRoot);

  const judged: Judged[] = [];
  for (const worktree of all.filter((wt) => wt.path.startsWith(prefix))) {
    const track = worktree.branch
      ? (await git('for-each-ref', '--format=%(upstream:track)', `refs/heads/${worktree.branch}`))
          .stdout
      : '';
    const facts: WorktreeFacts = {
      current: worktree.path === here,
      merged: (await git('merge-base', '--is-ancestor', worktree.head, 'origin/main')).code === 0,
      upstreamGone: track.includes('gone'),
      dirty: false,
    };
    // The status scan walks the whole checkout: only a worktree that would
    // otherwise be stale is worth one, and a live, locked or current one never is.
    if (judge(worktree, facts).stale) {
      facts.dirty = (await git('-C', worktree.path, 'status', '--porcelain')).stdout.trim() !== '';
    }
    judged.push({
      worktree,
      verdict: judge(worktree, facts),
      quarantine: `${main}/${QUARANTINE}/${worktree.path.slice(prefix.length)}`,
    });
  }
  return judged;
}

export interface Removal {
  path: string;
  removed: boolean;
  /** Where it went, why it was kept, or what went wrong. */
  note: string;
  /** The move itself failed — a defect to report, not a refusal. */
  failed: boolean;
}

/** Quarantine the stale worktrees that are removable; report every stale one. */
export async function removeStale(repoRoot: string, judged: Judged[]): Promise<Removal[]> {
  const removals: Removal[] = [];
  for (const { worktree, verdict, quarantine } of judged) {
    if (!verdict.stale) continue;
    const kept = (note: string, failed: boolean) =>
      removals.push({ path: worktree.path, removed: false, note, failed });
    if (!verdict.removable) {
      kept(verdict.blocker, false);
      continue;
    }
    if (existsSync(quarantine)) {
      kept(`${quarantine} already exists — delete it once nothing in it is needed`, true);
      continue;
    }
    mkdirSync(dirname(quarantine), { recursive: true });
    renameSync(worktree.path, quarantine);
    // The directory is gone from its path, so this drops git's record of the
    // worktree and nothing else: there is no file left there for it to delete.
    const res = await run(['git', 'worktree', 'remove', worktree.path], repoRoot);
    if (res.code !== 0) {
      kept(
        `moved to ${quarantine}, but git worktree remove exited ${res.code}: ${res.stderr.trim()}`,
        true,
      );
      continue;
    }
    removals.push({
      path: worktree.path,
      removed: true,
      note: `${verdict.why}; moved to ${quarantine} — rm -rf it once nothing in it is needed`,
      failed: false,
    });
  }
  return removals;
}
