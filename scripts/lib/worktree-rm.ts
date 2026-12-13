/**
 * Whether `bin/dev worktree rm` may delete a worktree: only when no work in it would be
 * lost. Its build trees, node_modules/ and .cache/clangd/ are disposable: they go with
 * everything in them, and are named first. `git worktree remove` refuses modified and
 * untracked files by itself, but deletes ignored ones without a word, and says nothing
 * about commits that exist nowhere else. The answer is a reason to keep it, or the proof
 * that it can go.
 */
import { existsSync, readdirSync, readlinkSync, realpathSync } from 'node:fs';
import { isAbsolute, join, resolve, sep } from 'node:path';

import { isBuildTree, stat } from './build-trees.ts';
import { isGateLog, some } from './clean.ts';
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

/** Directories whose own tool fills them: disposable, as a build tree is. */
const DISPOSABLE = ['node_modules', '.cache/clangd'];

/**
 * The ignored files of `path`: the disposable directories that go `whole`, unread, and
 * those that are somebody's (`mine`). Locks and gate logs are in neither.
 */
export function sortIgnored(path: string, ignored: string[]): { mine: string[]; whole: string[] } {
  const whole: string[] = [];
  const unknown = (entry: string): string[] => {
    const full = join(path, entry);
    const at = stat(full);
    if (at === undefined) return []; // Gone since git listed it.
    if (at.isDirectory()) {
      if (DISPOSABLE.includes(entry) || (/^build\/[^/]+$/.test(entry) && isBuildTree(full))) {
        whole.push(`${entry}/`);
        return [];
      }
      if (['build', 'tmp', 'tmp/locks', 'tmp/check', '.cache'].includes(entry))
        return readdirSync(full).flatMap((name) => unknown(`${entry}/${name}`));
      return [`${entry}/`];
    }
    // An empty file holds nothing to lose: a lock, most often.
    if (/^(?:build|tmp)\//.test(entry) && at.isFile() && at.size === 0) return [];
    if (entry.startsWith('tmp/locks/') && isLockFile(full)) return [];
    if (entry.startsWith('tmp/check/') && isGateLog(full)) return [];
    return [entry];
  };
  const mine = ignored.flatMap((entry) => unknown(entry.replace(/\/$/, '')));
  return { mine, whole: whole.sort() };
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

/** Why it must stay, with what to do about it; or why it can go, and what goes unread. */
export type Judgement = { keep: string } | { keep: null; proof: string[]; whole: string[] };

/**
 * For each worktree that is there, the commits made in it (its HEAD and the history of
 * that HEAD) which nothing else records. Its branch stays, with the history of that
 * branch; the history of HEAD goes. One question to git for all of them.
 */
export async function unsavedCommits(
  repoRoot: string,
  worktrees: Worktree[],
): Promise<Map<string, string[]>> {
  const git = async (args: string[], cwd = repoRoot, stdin?: string) => {
    const res = await run(['git', ...args], cwd, undefined, stdin);
    if (res.code !== 0) throw new Error(`git ${args.join(' ')} in ${cwd}: ${res.stderr.trim()}`);
    return res.stdout.split('\n').filter(Boolean);
  };
  const made = new Map<string, string[]>();
  for (const { path } of worktrees)
    if (existsSync(path))
      made.set(path, [
        ...(await git(['rev-parse', 'HEAD'], path)),
        ...(await git(['log', '-g', '--format=%H', 'HEAD'], path)),
      ]);
  if (made.size === 0) return made;
  const main = await mainCommit(repoRoot);
  const saved = [
    ...(await git(['log', '-g', '--format=%H', '--branches'])),
    ...(main === null ? [] : [main]),
  ];
  const asked = [...new Set([...made.values()].flat()), ...saved.map((oid) => `^${oid}`)];
  const lines = await git(
    ['rev-list', '--format=%H %h %s', '--stdin', '--not', '--branches', '--tags'],
    repoRoot,
    `${asked.join('\n')}\n`,
  );
  // Each commit also has a line `commit <oid>`, which matches no oid.
  const lost = new Map(lines.map((line) => [line.split(' ', 1)[0], line.replace(/^\S+ /, '')]));
  return new Map(
    [...made].map(([path, oids]) => [
      path,
      [...new Set(oids)].flatMap((oid) => lost.get(oid) ?? []),
    ]),
  );
}

/** `unsaved` is unsavedCommits', asked once for a listing; a removal asks anew. */
export async function judgeRemoval(
  repoRoot: string,
  wt: Worktree,
  unsaved?: Map<string, string[]>,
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
    .filter((line) => /^(?:[a-z]|S) /.test(line) && stat(join(path, line.slice(2))))
    .map((line) => line.slice(2));
  if (hidden.length > 0)
    return { keep: `git status ignores changes to ${some(hidden)} there (git update-index)` };
  const ignored = entries.filter((e) => e.startsWith('!! ')).map((e) => e.slice(3));
  const { mine, whole } = sortIgnored(path, ignored);
  if (mine.length > 0)
    return {
      keep: `it holds ignored files outside any build tree: ${some(mine)}. Move or delete them first`,
    };

  const lost = (unsaved ?? (await unsavedCommits(repoRoot, [wt]))).get(path);
  if (lost === undefined) return { keep: `${path} went away while this looked` };
  if (lost.length > 0)
    return {
      keep:
        `${lost.length} commit(s) made there are on no branch or tag: ${some(lost)}. ` +
        'Keep what you need: git branch <name> <commit>. Then, if the rest can go: ' +
        `git worktree remove ${shellWord(path)}`,
    };
  const proof = [
    'no modified or untracked file, and no ignored one but locks, gate logs and what is named below',
    'every commit made there is on a branch or a tag, and those stay',
  ];
  if (inside === null) proof.push('NOT checked on this system: processes working inside it');
  return { keep: null, proof, whole };
}
