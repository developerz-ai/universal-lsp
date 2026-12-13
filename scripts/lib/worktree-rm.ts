/**
 * Whether `bin/dev worktree rm` may delete a worktree: only when nothing in it would
 * be lost. `git worktree remove` refuses modified and untracked files by itself, but
 * deletes ignored ones without a word, and says nothing about commits that exist
 * nowhere else. The answer is a reason to keep it, or the proof that it can go.
 */
import { existsSync, lstatSync, readdirSync, realpathSync } from 'node:fs';
import { isAbsolute, join, resolve, sep } from 'node:path';

import { isBuildTree, isGateLog, some, strangers } from './clean.ts';
import { run } from './cmd.ts';
import { isLockFile } from './tree-lock.ts';
import {
  listWorktrees,
  type MergedPr,
  mainCommit,
  QUARANTINE,
  reachesMain,
  type Worktree,
} from './worktrees.ts';

export const HOME = '.claude/worktrees';

/** The worktrees this repo's tools make or move: under HOME, or quarantined by doctor. */
export async function ownWorktrees(repoRoot: string): Promise<{ main: string; own: Worktree[] }> {
  // The first entry is the main checkout, wherever this process runs from.
  const [first, ...rest] = await listWorktrees(repoRoot);
  const main = first?.path ?? repoRoot;
  const homes = [HOME, QUARANTINE].map((dir) => `${main}/${dir}/`);
  return { main, own: rest.filter(({ path }) => homes.some((home) => path.startsWith(home))) };
}

/** The worktree `name` means: its directory name, its branch, or its absolute path. */
export function findWorktree(main: string, own: Worktree[], name: string): Worktree | string {
  const found = own.filter(
    ({ path, branch }) =>
      (isAbsolute(name) && path === resolve(name)) ||
      branch === name ||
      [HOME, QUARANTINE].some((home) => path === `${main}/${home}/${name}`),
  );
  if (found.length === 1) return found[0] as Worktree;
  if (found.length > 1)
    return `'${name}' is ${found.map((wt) => wt.path).join(' and ')}: pass one path`;
  return `no worktree '${name}' under ${HOME}. bin/dev worktree list shows them`;
}

/** What git keeps in a worktree's own directory while an operation is half done. */
const IN_PROGRESS = [
  'rebase-merge',
  'rebase-apply',
  'MERGE_HEAD',
  'CHERRY_PICK_HEAD',
  'REVERT_HEAD',
  'BISECT_LOG',
];

/** Directories whose own tool fills them; nothing here can tell what else is inside. */
export const UNREAD = ['node_modules', '.cache/clangd'];

/** Ignored files of `path` no tool of ours made. Anything unrecognised counts, by name. */
export function keepsakes(path: string, ignored: string[]): string[] {
  const unknown = (entry: string): string[] => {
    const full = join(path, entry);
    const at = lstatSync(full);
    if (at.isDirectory()) {
      if (UNREAD.includes(entry)) return [];
      if (['build', 'tmp', 'tmp/locks', 'tmp/check', '.cache'].includes(entry))
        return readdirSync(full).flatMap((name) => unknown(`${entry}/${name}`));
      if (/^build\/[^/]+$/.test(entry) && isBuildTree(full))
        return strangers(full).map((file) => `${entry}/${file}`);
      return [`${entry}/`];
    }
    // An empty file holds nothing to lose: a lock, most often.
    if (/^(?:build|tmp)\//.test(entry) && at.isFile() && at.size === 0) return [];
    if (entry.startsWith('tmp/locks/') && isLockFile(full)) return [];
    if (entry.startsWith('tmp/check/') && isGateLog(full)) return [];
    return [entry];
  };
  return ignored.flatMap((entry) => unknown(entry.replace(/\/$/, '')));
}

const OID = /^(?:[a-f0-9]{40}|[a-f0-9]{64})$/;

interface Heads {
  /** The PRs whose head is in this checkout, the one that had to be fetched last. */
  heads: MergedPr[];
  problem: string | null;
}
/** By list: `worktree list` asks about the same one for every worktree. */
const available = new WeakMap<MergedPr[], Promise<Heads>>();

/** A PR head this checkout does not have is fetched, as objects only: no ref moves. */
function availableHeads(repoRoot: string, mergedPrs: MergedPr[]): Promise<Heads> {
  const look = async (prs: MergedPr[]) => {
    const asked = prs.map(({ headRefOid }) => `${headRefOid}^{commit}\n`).join('');
    const res = await run(['git', 'cat-file', '--batch-check'], repoRoot, undefined, asked);
    const lines = res.stdout.split('\n');
    const here = prs.filter((_, i) => / commit \d+$/.test(lines[i] ?? ''));
    return { here, missing: prs.filter((pr) => !here.includes(pr)) };
  };
  const ask = async (): Promise<Heads> => {
    const { here, missing } = await look(
      mergedPrs.filter(({ headRefOid }) => OID.test(headRefOid)),
    );
    if (missing.length === 0) return { heads: here, problem: null };
    const refs = missing.map(({ number }) => `refs/pull/${number}/head`);
    const fetched = await run(
      ['git', 'fetch', '--quiet', '--no-tags', '--no-write-fetch-head', 'origin', ...refs],
      repoRoot,
    );
    if (fetched.code !== 0)
      return { heads: here, problem: `the heads of merged PRs: ${fetched.stderr.trim()}` };
    return { heads: [...here, ...(await look(missing)).here], problem: null };
  };
  const known = available.get(mergedPrs) ?? ask();
  available.set(mergedPrs, known);
  return known;
}

/**
 * The PR merged into `main` whose head contains `head`, so that nothing of it would be
 * lost: GitHub keeps `refs/pull/N/head` after the branch is gone. The branch's name proves
 * nothing, and `head` may be older than the PR's last push.
 */
async function landedIn(
  repoRoot: string,
  head: string,
  mergedPrs: MergedPr[],
): Promise<{ pr: number | null; problem: string | null }> {
  const main = await mainCommit(repoRoot);
  if (main === null) return { pr: null, problem: null };
  const { heads, problem } = await availableHeads(repoRoot, mergedPrs);
  for (const pr of heads) {
    if (!(await reachesMain(repoRoot, head, pr.headRefOid))) continue;
    const merge = pr.mergeCommit?.oid ?? '';
    if (OID.test(merge) && (await reachesMain(repoRoot, merge, main)))
      return { pr: pr.number, problem: null };
  }
  return { pr: null, problem };
}

export type Judgement =
  /** Why it must stay, with what to do about it. `unmerged`: only merged PRs could change that. */
  | { keep: string; unmerged?: true }
  /** Why nothing is lost, and the build output that goes with it. */
  | { keep: null; proof: string[]; output: string[] };

export async function judgeRemoval(
  repoRoot: string,
  wt: Worktree,
  mergedPrs: MergedPr[],
): Promise<Judgement> {
  const { path } = wt;
  if (!existsSync(path)) return { keep: `${path} is gone already. Run: git worktree prune` };
  const real = realpathSync(path);
  if (real !== path) return { keep: `${path} resolves to ${real}, outside ${HOME}` };
  if (`${realpathSync(repoRoot)}${sep}`.startsWith(`${real}${sep}`))
    return { keep: 'this command runs from inside it. Run it from another checkout' };
  if (wt.locked !== null)
    return { keep: `it is locked${wt.locked ? ` (${wt.locked})` : ''}: somebody is using it` };

  const git = async (...args: string[]) => {
    const res = await run(['git', '-C', path, ...args], repoRoot);
    if (res.code !== 0) throw new Error(`git ${args.join(' ')} in ${path}: ${res.stderr.trim()}`);
    return res.stdout;
  };
  const gitDir = (await git('rev-parse', '--absolute-git-dir')).trim();
  const unfinished = IN_PROGRESS.filter((name) => existsSync(join(gitDir, name)));
  if (unfinished.length > 0)
    return { keep: `a git operation is half done there (${unfinished.join(', ')})` };

  const entries = (
    await git(
      'status',
      '--porcelain',
      '-z',
      '--untracked-files=normal',
      '--ignored=traditional',
      '--no-renames',
    )
  )
    .split('\0')
    .filter(Boolean);
  const dirty = entries.filter((entry) => !entry.startsWith('!! ')).map((entry) => entry.slice(3));
  if (dirty.length > 0) return { keep: `it has uncommitted or untracked files: ${some(dirty)}` };
  // `git status` keeps quiet about a file marked assume-unchanged (lower case) or skip-worktree (S).
  const hidden = (await git('ls-files', '-z', '-v'))
    .split('\0')
    .filter((line) => /^(?:[a-z]|S) /.test(line) && existsSync(join(path, line.slice(2))))
    .map((line) => line.slice(2));
  if (hidden.length > 0)
    return { keep: `git status ignores changes to ${some(hidden)} there (git update-index)` };
  const output = entries.filter((e) => e.startsWith('!! ')).map((e) => e.slice(3));
  const kept = keepsakes(path, output);
  if (kept.length > 0)
    return {
      keep: `it holds ignored files no build made: ${some(kept)}. Move or delete them first`,
    };

  const clean = 'clean: no modified, untracked or unrecognised ignored file';
  const head = (await git('rev-parse', 'HEAD')).trim();
  const tip = `${wt.branch ?? 'its detached HEAD'} (${head.slice(0, 7)})`;
  // Its branch stays, so a branch's commits are safe here. A detached HEAD goes with the
  // worktree, and a remote branch that still shows may be deleted: only what stays counts.
  const main = await mainCommit(repoRoot);
  const [refs, where] = wt.branch
    ? [['--remotes'], 'a remote']
    : [['--branches', ...(main === null ? [] : [main])], 'a local branch or main'];
  const commits = Number((await git('rev-list', '--count', head, '--not', ...refs)).trim());
  if (commits === 0)
    return { keep: null, proof: [clean, `every commit of ${tip} is on ${where}`], output };
  // A squash merge leaves the branch's own commits on no remote once GitHub deletes it.
  const { pr, problem } = await landedIn(repoRoot, head, mergedPrs);
  if (pr === null)
    return {
      keep:
        `${commits} commit(s) of ${tip} are not on ${where}, and not all in one merged PR. ` +
        `${wt.branch ? 'Push them' : 'Give them a branch'} first${problem === null ? '' : `. (Could not fetch ${problem})`}`,
      unmerged: true,
    };
  const landed = `${commits} commit(s) of ${tip} are not on ${where}, but all of them were merged into main as PR #${pr}`;
  return { keep: null, proof: [clean, landed], output };
}
