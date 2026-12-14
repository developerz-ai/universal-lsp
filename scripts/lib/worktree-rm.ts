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

/**
 * The directories in the worktree that a tool makes again. None that is a link or lies
 * behind one, and none that holds a file git tracks.
 */
export async function disposable(path: string): Promise<Disposable[]> {
  const dirs = [
    ...buildTrees(path).trees.map((name) => `build/${name}`),
    ...['node_modules', '.cache/clangd'],
  ].flatMap((dir) => {
    const seen = sits(path, dir);
    return seen?.isDirectory() ? [{ dir, seen }] : [];
  });
  if (dirs.length === 0) return [];
  const res = await run(['git', 'ls-files', '-z'], path);
  if (res.code !== 0) throw new Error(`git ls-files in ${path}: ${res.stderr.trim()}`);
  const passed = trail(
    res.stdout
      .split('\0')
      .filter(Boolean)
      .map((file) => `${path}/${file}`),
  );
  return dirs.filter(({ seen }) => !passed.has(identity(seen)));
}

const identity = ({ dev, ino }: Stats) => `${dev}:${ino}`;

/**
 * Everything the system passes through on its way to `paths`: each directory, each link,
 * and what that leads through in turn. By device and inode, for a name may have many
 * spellings on some disks.
 */
function trail(paths: string[]): Set<string> {
  const passed = new Set<string>();
  const walked = new Set<string>();
  const walk = (at: string) => {
    if (walked.has(at)) return;
    walked.add(at);
    if (dirname(at) !== at) walk(dirname(at));
    const here = stat(at);
    if (here === undefined) return;
    const known = passed.has(identity(here)); // A link met before: two can lead to each other.
    passed.add(identity(here));
    if (known || !here.isSymbolicLink()) return;
    // Not normalized: behind a link, `..` is what the system says it is.
    const target = readlinkSync(at);
    walk(isAbsolute(target) ? target : `${dirname(at)}/${target}`);
  };
  for (const path of paths) walk(path);
  return passed;
}

/** Delete one of them from the worktree, now at `path`, if it is still what was seen. */
export function dispose(path: string, { dir, seen }: Disposable) {
  const now = sits(path, dir);
  if (!now?.isDirectory() || now.ino !== seen.ino || now.dev !== seen.dev)
    throw new CleanError(`${path}/${dir} is not the directory it was`);
  if (dir.startsWith('build/')) removeAside(path, basename(dir), `${path}/${dir}`, seen);
  else rmSync(`${path}/${dir}`, { recursive: true, force: true });
}
