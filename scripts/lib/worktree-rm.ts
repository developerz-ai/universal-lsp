/**
 * Whether `bin/dev worktree rm` may delete a worktree: only when nothing in it would
 * be lost. `git worktree remove` refuses modified and untracked files by itself, but
 * deletes ignored ones without a word, and says nothing about commits that exist
 * nowhere else. The answer is a reason to keep it, or the proof that it can go.
 */
import { existsSync, lstatSync, readdirSync, readlinkSync, realpathSync } from 'node:fs';
import { isAbsolute, join, resolve, sep } from 'node:path';

import { isBuildTree } from './build-trees.ts';
import { isGateLog, some, sweep } from './clean.ts';
import { run, shellWord } from './cmd.ts';
import { isLockFile } from './tree-lock.ts';
import { listWorktrees, mainCommit, QUARANTINE, type Worktree } from './worktrees.ts';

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
        return sweep(full, true).map((file) => `${entry}/${file}`);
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

/** Pids of this user's processes that work inside `path`; null where nothing says. */
function insiders(path: string): string[] | null {
  if (!existsSync('/proc/self/cwd')) return null;
  return readdirSync('/proc').filter((pid) => {
    if (!/^\d+$/.test(pid)) return false;
    try {
      return `${readlinkSync(`/proc/${pid}/cwd`)}/`.startsWith(`${path}/`);
    } catch {
      return false; // It ended, or is another user's.
    }
  });
}

/** Why it must stay, with what to do about it; or why nothing is lost, and what goes. */
export type Judgement = { keep: string } | { keep: null; proof: string[]; output: string[] };

/** Every commit the branches have pointed at: it outlives a worktree. */
export async function branchHistory(repoRoot: string): Promise<string[]> {
  const res = await run(['git', 'log', '-g', '--format=%H', '--branches'], repoRoot);
  if (res.code !== 0) throw new Error(`git log -g --branches: ${res.stderr.trim()}`);
  return res.stdout.split('\n').filter(Boolean);
}

/** `history` is branchHistory's, read once for a listing; a removal reads it anew. */
export async function judgeRemoval(
  repoRoot: string,
  wt: Worktree,
  history?: string[],
): Promise<Judgement> {
  const { path } = wt;
  if (!existsSync(path)) return { keep: `${path} is gone already. Run: git worktree prune` };
  const real = realpathSync(path);
  if (real !== path) return { keep: `${path} resolves to ${real}, outside ${HOME}` };
  if (`${realpathSync(repoRoot)}${sep}`.startsWith(`${real}${sep}`))
    return { keep: 'this command runs from inside it. Run it from another checkout' };
  if (wt.locked !== null)
    return { keep: `it is locked${wt.locked ? ` (${wt.locked})` : ''}: somebody is using it` };

  const inside = insiders(path);
  if (inside !== null && inside.length > 0)
    return { keep: `a process works inside it (pid ${some(inside)}): leave it or end it first` };

  const git = async (args: string[], stdin?: string) => {
    const res = await run(['git', '-C', path, ...args], repoRoot, undefined, stdin);
    if (res.code !== 0) throw new Error(`git ${args.join(' ')} in ${path}: ${res.stderr.trim()}`);
    return res.stdout;
  };
  const gitDir = (await git(['rev-parse', '--absolute-git-dir'])).trim();
  const unfinished = IN_PROGRESS.filter((name) => existsSync(join(gitDir, name)));
  if (unfinished.length > 0)
    return { keep: `a git operation is half done there (${unfinished.join(', ')})` };

  const entries = (
    await git([
      'status',
      '--porcelain',
      '-z',
      '--untracked-files=normal',
      '--ignored=traditional',
      '--no-renames',
    ])
  )
    .split('\0')
    .filter(Boolean);
  const dirty = entries.filter((entry) => !entry.startsWith('!! ')).map((entry) => entry.slice(3));
  if (dirty.length > 0) return { keep: `it has uncommitted or untracked files: ${some(dirty)}` };
  // `git status` keeps quiet about a file marked assume-unchanged (lower case) or skip-worktree (S).
  const hidden = (await git(['ls-files', '-z', '-v']))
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

  // Its branch stays, with the history of that branch. The history of HEAD goes: a commit
  // made on no branch, or left behind by a rebase, may be recorded nowhere else.
  const main = await mainCommit(repoRoot);
  const asked = [
    (await git(['rev-parse', 'HEAD'])).trim(),
    ...(await git(['log', '-g', '--format=%H', 'HEAD'])).split('\n').filter(Boolean),
    ...(history ?? (await branchHistory(repoRoot))).map((oid) => `^${oid}`),
    ...(main === null ? [] : [`^${main}`]),
  ];
  const only = await git(
    ['rev-list', '--oneline', '--stdin', '--not', '--branches', '--tags'],
    `${asked.join('\n')}\n`,
  );
  const lost = only.split('\n').filter(Boolean);
  if (lost.length > 0)
    return {
      keep:
        `${lost.length} commit(s) made there are on no branch or tag: ${some(lost)}. ` +
        'Keep what you need: git branch <name> <commit>. Then, if the rest can go: ' +
        `git worktree remove ${shellWord(path)}`,
    };
  const proof = [
    'no modified, untracked or unrecognised ignored file',
    'every commit made there is on a branch or a tag, and those stay',
  ];
  if (inside === null) proof.push('NOT checked on this system: processes working inside it');
  return { keep: null, proof, output };
}
