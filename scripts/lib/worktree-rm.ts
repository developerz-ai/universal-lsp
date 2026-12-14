/**
 * What `bin/dev worktree rm` may do. It deletes only what a tool makes again: the build
 * trees, node_modules/ and .cache/clangd/ of a worktree nobody uses. What is left is moved,
 * not judged: which file or commit is the only copy is for its owner to say.
 */
import { existsSync, readdirSync, readlinkSync, realpathSync, rmSync, type Stats } from 'node:fs';
import { basename, dirname, isAbsolute, resolve, sep } from 'node:path';

import { buildTrees, stat } from './build-trees.ts';
import { CleanError, removeAside } from './clean.ts';
import { run } from './cmd.ts';
import { scratchDir } from './scratch.ts';
import { listWorktrees, QUARANTINE, type Worktree } from './worktrees.ts';

export const HOME = '.claude/worktrees';

/** The worktrees this repo's tools make or move: under HOME, or put aside in QUARANTINE. */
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

/** Where each of this user's processes works; null where nothing says. */
export function workingDirs(): { pid: string; cwd: string }[] | null {
  if (!existsSync('/proc/self/cwd')) return null;
  return readdirSync('/proc').flatMap((pid) => {
    if (!/^\d+$/.test(pid)) return [];
    try {
      return [{ pid, cwd: readlinkSync(`/proc/${pid}/cwd`) }];
    } catch {
      return []; // It ended, or is another user's.
    }
  });
}

/** Why nothing may touch this worktree now, or null. */
export function inUse(
  repoRoot: string,
  { path, locked }: Worktree,
  dirs: ReturnType<typeof workingDirs>,
): string | null {
  if (!existsSync(path)) return 'it is gone already. Run: git worktree prune';
  const real = realpathSync(path);
  if (real !== path) return `it resolves to ${real}, outside ${HOME}`;
  if (`${realpathSync(repoRoot)}${sep}`.startsWith(`${real}${sep}`))
    return 'this command runs from inside it. Run it from another checkout';
  if (locked !== null) return `it is locked${locked ? ` (${locked})` : ''}`;
  const pids = dirs?.filter(({ cwd }) => `${cwd}/`.startsWith(`${path}/`)).map(({ pid }) => pid);
  return pids?.length ? `a process works inside it (pid ${pids.slice(0, 5).join(', ')})` : null;
}

/** A directory that goes with everything in it, and what it was when that was decided. */
export interface Disposable {
  dir: string;
  seen: Stats;
}

const sits = (path: string, dir: string) =>
  stat(`${path}/${dirname(dir)}`)?.isDirectory() ? stat(`${path}/${dir}`) : undefined;

/** A git command's answer. It writes nothing in the worktree or beside its index. */
async function ask(path: string, args: string[], env = process.env, stdin?: string) {
  const res = await run(['git', '--no-optional-locks', ...args], path, env, stdin);
  if (res.code !== 0) throw new Error(`git ${args[0]} in ${path}: ${res.stderr.trim()}`);
  return res.stdout;
}
const entries = (answer: string) => answer.split('\0').filter(Boolean);

/**
 * The directories in the worktree that a tool makes again. None is a link, lies behind one,
 * or holds a file that git tracks.
 */
export async function disposable(path: string): Promise<Disposable[]> {
  const dirs = [
    ...buildTrees(path).trees.map((name) => `build/${name}`),
    ...['node_modules', '.cache/clangd'],
  ].flatMap((dir) => {
    const seen = sits(path, dir);
    return seen?.isDirectory() ? [{ dir, seen }] : [];
  });
  const tracked = dirs.length > 0 ? entries(await ask(path, ['ls-files', '-z'])) : [];
  return dirs.filter(({ dir }) => !tracked.some((file) => `${file}/`.startsWith(`${dir}/`)));
}

/**
 * The tracked files whose content differs from what git has. Without any, deleting a
 * directory loses no tracked work, whatever link or spelling leads into it; so nobody has
 * to find out which do.
 *
 * Asked with a copy of the index that has the names and contents only. The real one also
 * says when a file was last looked at, to the second, and which files not to look at
 * (assume-unchanged, skip-worktree): with the copy git has to read every file.
 */
export async function changed(path: string): Promise<string[]> {
  using scratch = scratchDir('ulsp-index-');
  const env = { ...process.env, GIT_INDEX_FILE: `${scratch.dir}/index` };
  const staged = await ask(path, ['ls-files', '--stage', '-z']);
  await ask(path, ['update-index', '-z', '--index-info'], env, staged);
  const status = ['status', '--porcelain', '-z', '--untracked-files=no', '--no-renames'];
  return entries(await ask(path, status, env)).map((line) => line.slice(3));
}

/** Delete one of them from the worktree, now at `path`, if it is still what was seen. */
export function dispose(path: string, { dir, seen }: Disposable) {
  const now = sits(path, dir);
  if (!now?.isDirectory() || now.ino !== seen.ino || now.dev !== seen.dev)
    throw new CleanError(`${path}/${dir} is not the directory it was`);
  if (dir.startsWith('build/')) removeAside(path, basename(dir), `${path}/${dir}`, seen);
  else rmSync(`${path}/${dir}`, { recursive: true, force: true });
}
