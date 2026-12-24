/**
 * When a file last changed, as far as anything that could change what reading
 * it returns: the file, every directory on the way to it, and every symlink the
 * path resolves through. scripts/lib/tidy-cache.ts trusts nothing that changed
 * after a lint run began.
 */
import { lstat, readlink } from 'node:fs/promises';
import { dirname, isAbsolute, parse, sep } from 'node:path';

interface LinkTimes {
  dev: number;
  ino: number;
  mtimeMs: number;
  ctimeMs: number;
  isSymbolicLink(): boolean;
}

/** The two calls fileChangedAt makes; tests pass times they choose. */
export interface LinkFs {
  lstat(path: string): Promise<LinkTimes>;
  readlink(path: string): Promise<string>;
}

/** Which directory each path was when a run began: `device:inode` (standingAbove). */
export type Standing = ReadonlyMap<string, string>;

const identity = (node: LinkTimes) => `${node.dev}:${node.ino}`;

/**
 * The directories above `roots`, none of them a root or inside one, and which directory each
 * is now. `roots` are where headers are searched: a file added above them changes what no
 * include finds. The home directory is one, and something writes to it every few seconds:
 * by its times alone, no verdict made on a developer's machine was ever kept.
 */
export async function standingAbove(
  roots: readonly string[],
  fs: LinkFs = { lstat, readlink },
): Promise<Standing> {
  const above = new Set<string>();
  for (const root of roots)
    for (let at = dirname(root); at !== dirname(at); at = dirname(at)) above.add(at);
  const inside = (path: string) =>
    roots.some((root) => path === root || path.startsWith(root + sep));
  const standing = new Map<string, string>();
  for (const path of above) {
    if (inside(path)) continue;
    const node = await fs.lstat(path).catch(() => undefined);
    // A link, or gone: left out, so its times count.
    if (node !== undefined && !node.isSymbolicLink()) standing.set(path, identity(node));
  }
  return standing;
}

/** Symlinks one resolution may follow, as the kernel's ELOOP limit. */
const MAX_LINKS = 40;

/**
 * When what `path` names last changed, in ms since the epoch; undefined when
 * it does not resolve (gone, dangling, a link loop). The path is resolved by
 * hand, one component at a time, and the latest mtime/ctime of EVERY node the
 * resolution touches counts: each directory (one moved into place has a new
 * ctime), each symlink, including links reached through other links (a link
 * retargeted anywhere in a chain has a new ctime while its targets keep old
 * ones), and the file (a replacement that kept an old mtime, `cp -p`, cannot
 * keep an old ctime). A directory's times also move when a file is added in
 * it: such a run is not cached, the safe direction, unless the directory is in
 * `standing` and still the one it was: then only a replacement would count.
 */
export async function fileChangedAt(
  path: string,
  fs: LinkFs = { lstat, readlink },
  standing: Standing = new Map(),
): Promise<number | undefined> {
  let latest = 0;
  let links = 0;
  // The tree moving under the walk (a link gone, or no longer a link, between
  // two calls) means unresolved: not stored, never an error in a clean lint.
  const moved = (error: NodeJS.ErrnoException) => {
    if (['ENOENT', 'ENOTDIR', 'EINVAL'].includes(error.code ?? '')) return undefined;
    throw error;
  };
  const walk = async (absolute: string): Promise<string | undefined> => {
    // From the native root (`/`, `C:\`).
    const { root } = parse(absolute);
    let at = root;
    // A backslash is a name character on POSIX, a separator only on Windows.
    for (const part of absolute.slice(root.length).split(sep === '/' ? '/' : /[\\/]/)) {
      if (part === '' || part === '.') continue;
      if (part === '..') {
        at = dirname(at);
        continue;
      }
      const next = at.endsWith(sep) ? `${at}${part}` : `${at}${sep}${part}`;
      const node = await fs.lstat(next).catch(moved);
      if (node === undefined) return undefined;
      if (standing.get(next) !== identity(node))
        latest = Math.max(latest, node.mtimeMs, node.ctimeMs);
      if (!node.isSymbolicLink()) {
        at = next;
        continue;
      }
      links += 1;
      if (links > MAX_LINKS) return undefined;
      const target = await fs.readlink(next).catch(moved);
      if (target === undefined) return undefined;
      // Joined as text: path.join would fold `x/..` before `x` is resolved.
      const resolved = await walk(isAbsolute(target) ? target : `${at}${sep}${target}`);
      if (resolved === undefined) return undefined;
      at = resolved;
    }
    return at;
  };
  const absolute = isAbsolute(path) ? path : `${process.cwd()}${sep}${path}`;
  return (await walk(absolute)) === undefined ? undefined : latest;
}

/** Further ahead than this, a change time is another clock's, not this run's own last write. */
const OWN_WRITE_MS = 1000;

/**
 * Now, for a run that has just written `path`: once the clock is past that write. A file's time
 * has fractions of a millisecond and the clock has none, so a run that began in the millisecond
 * of its own last write took that write for an edit made during it, and clang-tidy then linted
 * every replayed file again: 829 of them on 2026-12-24, until the job's time was up.
 */
export async function startAfter(
  path: string,
  clock: () => number = Date.now,
  changedAt: (path: string) => Promise<number | undefined> = fileChangedAt,
): Promise<number> {
  const written = (await changedAt(path)) ?? 0;
  let now = clock();
  while (now <= written && written - now < OWN_WRITE_MS) {
    await Bun.sleep(1);
    now = clock();
  }
  return now;
}
