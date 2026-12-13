/**
 * Whether `bin/dev worktree rm` may delete a worktree: only when nothing in it would
 * be lost. `git worktree remove` refuses modified and untracked files by itself, but
 * deletes ignored ones without a word, and says nothing about commits that exist
 * nowhere else. The answer is a reason to keep it, or the proof that it can go.
 */
import { existsSync, lstatSync, readdirSync, realpathSync } from 'node:fs';
import { isAbsolute, join, resolve, sep } from 'node:path';

import { CHECK_LOG, isBuildTree } from './clean.ts';
import { run } from './cmd.ts';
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

/** Ignored files of `path` no tool of ours made. Anything unrecognised counts, by name. */
export function keepsakes(path: string, ignored: string[]): string[] {
  const inside = (dir: string) => readdirSync(join(path, dir)).map((name) => `${dir}${name}`);
  const isDir = (entry: string) => lstatSync(join(path, entry)).isDirectory();
  // An empty file holds nothing to lose: a lock, most often.
  const empty = (entry: string) => {
    const at = lstatSync(join(path, entry));
    return at.isFile() && at.size === 0;
  };
  const ours = (entry: string): boolean => {
    const name = entry.replace(/\/$/, '');
    if (entry === 'node_modules/') return isDir(name); // bun install's.
    if (entry === '.cache/') return inside(entry).every((e) => e === '.cache/clangd' && isDir(e));
    if (!/^(?:build|tmp)\//.test(entry)) return false;
    const [top, child, ...rest] = name.split('/');
    if (rest.length > 0 || child === undefined) return false;
    if (top === 'build') return isBuildTree(join(path, name)) || empty(name);
    if (child === 'locks')
      return isDir(name) && readdirSync(join(path, name)).every((e) => e.endsWith('.lock'));
    if (child === 'check')
      return isDir(name) && readdirSync(join(path, name)).every((e) => CHECK_LOG.test(e));
    return empty(name);
  };
  return ignored
    .flatMap((entry) =>
      ['build/', 'tmp/'].includes(entry) && isDir(entry) ? inside(entry) : [entry],
    )
    .filter((entry) => !ours(entry));
}

const OID = /^(?:[a-f0-9]{40}|[a-f0-9]{64})$/;

/**
 * The PR merged into `main` whose head contains `head`, so that nothing of it would be
 * lost: GitHub keeps `refs/pull/N/head` after the branch is gone. The branch's name proves
 * nothing, and `head` may be older than the PR's last push. A PR head this checkout does
 * not have is fetched, as objects only: no ref moves.
 */
async function landedIn(
  repoRoot: string,
  head: string,
  mergedPrs: MergedPr[],
): Promise<{ pr: number | null; problem: string | null }> {
  const main = await mainCommit(repoRoot);
  if (main === null) return { pr: null, problem: null };
  const here = async ({ headRefOid }: MergedPr) =>
    (await run(['git', 'cat-file', '-e', `${headRefOid}^{commit}`], repoRoot)).code === 0;
  const containing = async (prs: MergedPr[]) => {
    for (const pr of prs) {
      if (!(await reachesMain(repoRoot, head, pr.headRefOid))) continue;
      const merge = pr.mergeCommit?.oid ?? '';
      if (OID.test(merge) && (await reachesMain(repoRoot, merge, main))) return pr.number;
    }
    return null;
  };

  const known: MergedPr[] = [];
  const missing: MergedPr[] = [];
  for (const pr of mergedPrs.filter(({ headRefOid }) => OID.test(headRefOid)))
    ((await here(pr)) ? known : missing).push(pr);
  const pr = await containing(known);
  if (pr !== null || missing.length === 0) return { pr, problem: null };
  const refs = missing.map(({ number }) => `refs/pull/${number}/head`);
  const fetched = await run(
    ['git', 'fetch', '--quiet', '--no-tags', '--no-write-fetch-head', 'origin', ...refs],
    repoRoot,
  );
  if (fetched.code !== 0)
    return { pr: null, problem: `the heads of merged PRs: ${fetched.stderr.trim()}` };
  const arrived: MergedPr[] = [];
  for (const candidate of missing) if (await here(candidate)) arrived.push(candidate);
  return { pr: await containing(arrived), problem: null };
}

const some = (files: string[]) =>
  `${files.slice(0, 5).join(', ')}${files.length > 5 ? ` and ${files.length - 5} more` : ''}`;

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
  const commits = Number((await git('rev-list', '--count', head, '--not', '--remotes')).trim());
  if (commits === 0)
    return { keep: null, proof: [clean, `every commit of ${tip} is on a remote`], output };
  // A squash merge leaves the branch's own commits on no remote once GitHub deletes it.
  const { pr, problem } = await landedIn(repoRoot, head, mergedPrs);
  if (pr === null)
    return {
      keep:
        `${commits} commit(s) of ${tip} are on no remote and not all in one merged PR. Push them ` +
        `first${problem === null ? '' : `. (Could not fetch ${problem})`}`,
      unmerged: true,
    };
  const landed = `${commits} commit(s) of ${tip} are on no remote, but all of them were merged into main as PR #${pr}`;
  return { keep: null, proof: [clean, landed], output };
}
