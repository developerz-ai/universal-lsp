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
 * Only a clean worktree whose work is already on `origin/main` goes: every
 * commit an ancestor of it, or — this repo squash-merges, so that is the usual
 * case — HEAD is the head of a merged pull request whose merge commit is still on
 * `origin/main` (`mergedPrs`, from `gh`), or a commit of one: a workstream's branch, merged
 * into the one the pull request was of and not reverted there (`lostFrom`). A commit made after
 * the merge exists nowhere else, so a HEAD that moved on keeps its worktree. A stale branch
 * with neither is reported with the command to run and left alone.
 */
import { existsSync, mkdirSync, realpathSync } from 'node:fs';
import { dirname } from 'node:path';

import { run, shellWord } from './cmd.ts';

/** The only ref merge proof may come from: a local branch or tag named `origin/main` is not it. */
export const MAIN_REF = 'refs/remotes/origin/main';

/**
 * The commit `refs/remotes/origin/main` names, read as that exact ref
 * (`show-ref --verify`); null when it does not exist. A rev-parse of the same
 * name falls back to look-alike refs such as a tag spelled
 * `refs/tags/refs/remotes/origin/main`.
 */
export async function mainCommit(repoRoot: string): Promise<string | null> {
  const res = await run(['git', 'show-ref', '--verify', '--hash', MAIN_REF], repoRoot);
  return res.code === 0 ? res.stdout.trim() || null : null;
}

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

/** Parse NUL-delimited worktree records so paths and lock reasons stay literal. */
export function parseWorktrees(porcelain: string): Worktree[] {
  const worktrees: Worktree[] = [];
  for (const block of porcelain.split('\0\0')) {
    const wt: Worktree = { path: '', head: '', branch: null, locked: null };
    for (const line of block.split('\0')) {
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

export async function listWorktrees(repoRoot: string): Promise<Worktree[]> {
  const res = await run(['git', 'worktree', 'list', '--porcelain', '-z'], repoRoot);
  if (res.code !== 0) throw new Error(`git worktree list failed: ${res.stderr.trim()}`);
  return parseWorktrees(res.stdout);
}

/** What a merged pull request says of a commit. */
export interface PrFacts {
  /** The one it went into, if any: as its head, or as a commit of it. */
  mergedPr: number | null;
  /** What of its work that one may have landed without, to be read after `merged as PR #9, `. */
  lost: string | null;
}

export interface WorktreeFacts extends PrFacts {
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

export const mergedAs = (name: string, { mergedPr, lost }: PrFacts) =>
  `${name} merged as PR #${mergedPr}${lost === null ? '' : `, ${lost}`}`;

/**
 * A locked worktree has a live owner (the agent harness locks the ones it is
 * using) and the current one is in use by definition: neither is ever stale.
 */
export function judge(wt: Worktree, facts: WorktreeFacts): Verdict {
  if (facts.current || wt.locked !== null) return { stale: false };
  if (!facts.merged && !facts.upstreamGone && facts.mergedPr === null) return { stale: false };

  const name = wt.branch ?? `detached ${wt.head.slice(0, 7)}`;
  const why = facts.merged
    ? `${name} is merged into origin/main`
    : facts.mergedPr !== null
      ? mergedAs(name, facts)
      : `upstream of ${name} is gone`;
  if (facts.unclean !== null) {
    return { stale: true, why, removable: false, blocker: facts.unclean };
  }
  if (!facts.merged && facts.mergedPr === null) {
    return {
      stale: true,
      why,
      removable: false,
      blocker:
        'its commits are not in origin/main (a squash merge looks like this) — ' +
        `check, then: git worktree remove ${shellWord(wt.path)}`,
    };
  }
  if (!facts.merged && facts.lost !== null) {
    const blocker = `${why}: check, then: git worktree remove ${shellWord(wt.path)}`;
    return { stale: true, why, removable: false, blocker };
  }
  return { stale: true, why, removable: true };
}

export interface Judged {
  worktree: Worktree;
  verdict: Verdict;
  /** Where `removeStale` moves this worktree. */
  quarantine: string;
}

/** A merged pull request with its head and the commit GitHub landed. */
export interface MergedPr {
  number: number;
  headRefName: string;
  headRefOid: string;
  mergeCommit: { oid: string } | null;
}

export const MERGED_PRS_LIMIT = 500;

/**
 * The merged PRs doctor takes as proof that work is on main: merged INTO main,
 * in the repository `origin` points at. A PR squash-merged into another branch
 * never reached main, and `gh` otherwise asks the repo GH_REPO or the current
 * default names, which may be a fork.
 */
export function mergedPrsArgv(repo: string): string[] {
  return [
    'gh',
    'pr',
    'list',
    '--repo',
    repo,
    '--state',
    'merged',
    '--base',
    'main',
    '--limit',
    String(MERGED_PRS_LIMIT),
    '--json',
    'number,headRefName,headRefOid,mergeCommit',
  ];
}

/** `owner/name` of a GitHub remote URL (https or ssh); null for anything else. */
export function githubRepoOf(url: string): string | null {
  // The host exactly: `notgithub.com/...` is someone else's server.
  const m =
    /^(?:https:\/\/(?:[^@/]+@)?github\.com\/|ssh:\/\/git@github\.com\/|git@github\.com:)([\w.-]+)\/([\w.-]+?)(?:\.git)?\/?$/.exec(
      url.trim(),
    );
  return m ? `${m[1]}/${m[2]}` : null;
}

/** Is `commit` part of `of`? Asked of the stored commit graph, whatever replace refs say here. */
async function isPartOf(repoRoot: string, commit: string, of: string): Promise<boolean> {
  const argv = ['git', '--no-replace-objects', 'merge-base', '--is-ancestor', commit, of];
  return (await run(argv, repoRoot)).code === 0;
}

export const NO_PR: PrFacts = { mergedPr: null, lost: null };

/**
 * What the pull request that ended at `whole` landed without of the work of `head`, a commit of
 * it: a workstream that was merged in and then reverted is part of it all the same. Asked by
 * merging that work in once more: a file this changes lacks it. Where somebody went on in the
 * same lines it conflicts, and that is no loss.
 */
async function lostFrom(
  repoRoot: string,
  main: string,
  whole: string,
  head: string,
): Promise<string | null> {
  const git = (...args: string[]) => run(['git', '--no-replace-objects', ...args], repoRoot);
  const base = (await git('merge-base', main, head)).stdout.trim();
  const how = ['--write-tree', '-z', '--name-only', '--no-messages', `--merge-base=${base}`];
  const again = await git('merge-tree', ...how, whole, head);
  const [tree = '', ...conflicts] = again.stdout.split('\0');
  const differ = await git('diff-tree', '-r', '-z', '--name-only', '--no-renames', whole, tree);
  // 1 is a conflict. Git before 2.40 takes no --merge-base.
  if (again.code > 1 || differ.code !== 0)
    return 'and this git cannot tell whether its work is in there';
  const lost = differ.stdout.split('\0').filter((path) => path !== '' && !conflicts.includes(path));
  if (lost.length === 0) return null;
  const more = lost.length > 3 ? ` and ${lost.length - 3} more` : '';
  return `without what it did to ${lost.slice(0, 3).join(', ')}${more} (reverted?)`;
}

const OID = /^(?:[a-f0-9]{40}|[a-f0-9]{64})$/;

/**
 * The pull request that brought `head` to main: its own, by name and exact head, or one that
 * holds it among its commits. Proof only while what GitHub landed is on main's history now.
 */
export async function mergedPrOf(
  repoRoot: string,
  main: string | null,
  branch: string | null,
  head: string,
  prs: MergedPr[],
): Promise<PrFacts> {
  if (main === null || branch === null) return NO_PR;
  const landed = async ({ mergeCommit }: MergedPr) =>
    OID.test(mergeCommit?.oid ?? '') && (await isPartOf(repoRoot, mergeCommit?.oid ?? '', main));
  for (const pr of prs)
    if (pr.headRefName === branch && pr.headRefOid === head && (await landed(pr)))
      return { mergedPr: pr.number, lost: null };

  // One question for all of them first: most branches are part of none.
  const heads = prs.map(({ headRefOid }) => headRefOid).filter((oid) => OID.test(oid));
  const argv = ['rev-list', '--ignore-missing', '--max-count=1', head, '--not', ...heads];
  const left = await run(['git', '--no-replace-objects', ...argv], repoRoot);
  if (left.code !== 0 || left.stdout.trim() !== '') return NO_PR;
  for (const pr of prs)
    if (OID.test(pr.headRefOid) && (await isPartOf(repoRoot, head, pr.headRefOid)))
      if (await landed(pr))
        return { mergedPr: pr.number, lost: await lostFrom(repoRoot, main, pr.headRefOid, head) };
  return NO_PR;
}

/** Every worktree under `<main checkout>/.claude/worktrees/`, judged. */
export async function inspectWorktrees(
  repoRoot: string,
  mergedPrs: MergedPr[] = [],
): Promise<Judged[]> {
  const git = (...args: string[]) => run(['git', ...args], repoRoot);
  // The first entry is the main checkout, wherever this process runs from.
  const all = await listWorktrees(repoRoot);
  const main = all[0]?.path;
  const prefix = `${main}/.claude/worktrees/`;
  const here = realpathSync(repoRoot);

  // The exact remote-tracking ref, never a look-alike (mainCommit).
  const mainTip = await mainCommit(repoRoot);
  const judged: Judged[] = [];
  for (const worktree of all.filter((wt) => wt.path.startsWith(prefix))) {
    const track = worktree.branch
      ? (await git('for-each-ref', '--format=%(upstream:track)', `refs/heads/${worktree.branch}`))
          .stdout
      : '';
    const merged = mainTip !== null && (await isPartOf(repoRoot, worktree.head, mainTip));
    const facts: WorktreeFacts = {
      current: worktree.path === here,
      merged,
      upstreamGone: track.includes('gone'),
      ...(merged
        ? NO_PR
        : await mergedPrOf(repoRoot, mainTip, worktree.branch, worktree.head, mergedPrs)),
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

/** Move a worktree to `quarantine`; what went wrong, or null. */
export async function moveWorktree(
  repoRoot: string,
  path: string,
  quarantine: string,
): Promise<string | null> {
  if (existsSync(quarantine))
    return `${quarantine} already exists — remove it once nothing in it is needed`;
  // A quarantine that is a symlink would carry the tree, ignored `.env`
  // included, to wherever the link points.
  const parent = dirname(quarantine);
  mkdirSync(parent, { recursive: true });
  if (realpathSync(parent) !== parent)
    return `${parent} resolves to ${realpathSync(parent)}, outside this checkout`;
  const res = await run(['git', 'worktree', 'move', path, quarantine], repoRoot);
  return res.code === 0 ? null : `git worktree move exited ${res.code}: ${res.stderr.trim()}`;
}

/**
 * Quarantine the stale worktrees that are removable; report every stale one.
 *
 * `judged` says which to consider; each is judged AGAIN just before it moves.
 * Time passes between the report and the fix, and a worktree that was locked,
 * committed to or edited since then is no longer the one that was judged.
 */
export async function removeStale(
  repoRoot: string,
  judged: Judged[],
  mergedPrs: MergedPr[] = [],
): Promise<Removal[]> {
  const removals: Removal[] = [];
  for (const { worktree, verdict: reported, quarantine } of judged) {
    if (!reported.stale) continue;
    const kept = (note: string, failed: boolean) =>
      removals.push({ path: worktree.path, removed: false, note, failed });
    const verdict = (await inspectWorktrees(repoRoot, mergedPrs)).find(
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
    const problem = await moveWorktree(repoRoot, worktree.path, quarantine);
    if (problem !== null) {
      kept(problem, true);
      continue;
    }
    removals.push({
      path: worktree.path,
      removed: true,
      note:
        `${verdict.why}; moved to ${quarantine} — once nothing in it is needed: ` +
        `git worktree remove ${shellWord(quarantine)}`,
      failed: false,
    });
  }
  return removals;
}
