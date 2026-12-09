/**
 * Agent worktrees under `.claude/worktrees/` outlive their branches: the PR
 * merges, the directory and its build tree stay. This decides which are stale
 * and which of those can go — `bin/dev doctor` lists them, `bin/dev doctor
 * --fix` moves the ones that can go into `QUARANTINE`.
 *
 * Moved, never deleted. `git worktree remove` deletes ignored files without
 * asking, and nothing about an ignored file — not its name, not its directory —
 * proves it is build output and not someone's only copy of a `.env` or a note.
 * `git worktree move` keeps every byte, including one written or staged after
 * the worktree was judged: the files, and the index and HEAD git holds for them.
 * It stays a worktree, at its new path, until the person who knows what is in
 * it removes it.
 *
 * Only a clean worktree whose every commit is already in `origin/main` goes. A
 * squash-merged branch is stale (its upstream is gone) but its commits are not
 * ancestors of main, so it is reported with the command to run and left alone.
 */
import { existsSync, mkdirSync, realpathSync } from 'node:fs';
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

/** Parse literal NUL-delimited records, or ordinary porcelain from older Git. */
export function parseWorktrees(porcelain: string): Worktree[] {
  const worktrees: Worktree[] = [];
  const separator = porcelain.includes('\0') ? '\0' : '\n';
  for (const block of porcelain.split(separator + separator)) {
    const wt: Worktree = { path: '', head: '', branch: null, locked: null };
    for (const line of block.split(separator)) {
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

export async function listWorktrees(repoRoot: string, allowLegacy = false): Promise<Worktree[]> {
  const command = ['git', 'worktree', 'list', '--porcelain'];
  const literal = await run([...command, '-z'], repoRoot, { ...process.env, LC_ALL: 'C' });
  if (literal.code === 0) return parseWorktrees(literal.stdout);
  if (/unknown (?:switch|option).*['`]-?z['`]/.test(literal.stderr)) {
    if (!allowLegacy) throw new Error('disk inventory needs Git 2.36 or later for literal paths');
    const plain = await run(command, repoRoot);
    if (plain.code === 0) return parseWorktrees(plain.stdout);
    throw new Error(`git worktree list failed: ${plain.stderr.trim()}`);
  }
  throw new Error(`git worktree list failed: ${literal.stderr.trim()}`);
}

export interface WorktreeFacts {
  /** This process runs inside it. */
  current: boolean;
  /** HEAD is an ancestor of `origin/main`. */
  merged: boolean;
  /** The branch tracks a remote branch that no longer exists. */
  upstreamGone: boolean;
  /**
   * Why the tree cannot be called clean — modified or untracked files (ignored
   * ones do not count), or a status scan that failed; `null` when it is clean.
   */
  unclean: string | null;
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
  if (facts.unclean !== null) {
    return { stale: true, why, removable: false, blocker: facts.unclean };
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
  const all = await listWorktrees(repoRoot, true);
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
      unclean: null,
    };
    // The status scan walks the whole checkout: only a worktree that would
    // otherwise be stale is worth one, and a live, locked or current one never is.
    if (judge(worktree, facts).stale) {
      // Untracked files asked for by name: status.showUntrackedFiles=no hides them.
      const status = await git(
        '-C',
        worktree.path,
        'status',
        '--porcelain',
        '--untracked-files=normal',
      );
      if (status.code !== 0) facts.unclean = `git status failed there: ${status.stderr.trim()}`;
      else if (status.stdout.trim() !== '') facts.unclean = 'it has uncommitted or untracked files';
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

/**
 * Quarantine the stale worktrees that are removable; report every stale one.
 *
 * `judged` says which to consider; each is judged AGAIN just before it moves.
 * Time passes between the report and the fix, and a worktree that was locked,
 * committed to or edited since then is no longer the one that was judged.
 */
export async function removeStale(repoRoot: string, judged: Judged[]): Promise<Removal[]> {
  const git = (...args: string[]) => run(['git', ...args], repoRoot);
  const removals: Removal[] = [];
  for (const { worktree, verdict: reported, quarantine } of judged) {
    if (!reported.stale) continue;
    const kept = (note: string, failed: boolean) =>
      removals.push({ path: worktree.path, removed: false, note, failed });
    const verdict = (await inspectWorktrees(repoRoot)).find(
      (j) => j.worktree.path === worktree.path,
    )?.verdict;
    if (!verdict?.stale) {
      kept('it is no longer stale — locked, committed to or removed since it was judged', false);
      continue;
    }
    if (!verdict.removable) {
      kept(verdict.blocker, false);
      continue;
    }
    if (existsSync(quarantine)) {
      kept(`${quarantine} already exists — remove it once nothing in it is needed`, true);
      continue;
    }
    // A quarantine that is a symlink would carry the tree, ignored `.env`
    // included, to wherever the link points.
    const parent = dirname(quarantine);
    mkdirSync(parent, { recursive: true });
    if (realpathSync(parent) !== parent) {
      kept(`${parent} resolves to ${realpathSync(parent)}, outside this checkout`, true);
      continue;
    }
    const res = await git('worktree', 'move', worktree.path, quarantine);
    if (res.code !== 0) {
      kept(`git worktree move exited ${res.code}: ${res.stderr.trim()}`, true);
      continue;
    }
    removals.push({
      path: worktree.path,
      removed: true,
      note:
        `${verdict.why}; moved to ${quarantine} — once nothing in it is needed: ` +
        `git worktree remove ${quarantine}`,
      failed: false,
    });
  }
  return removals;
}
