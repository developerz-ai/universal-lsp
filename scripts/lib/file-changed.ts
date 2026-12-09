/**
 * When a file last changed, as far as anything that could change what reading
 * it returns: the file, every directory on the way to it, and every symlink the
 * path resolves through. scripts/lib/tidy-cache.ts trusts nothing that changed
 * after a lint run began.
 */
import { lstat, readlink } from 'node:fs/promises';
import { dirname, isAbsolute, parse, sep } from 'node:path';

interface LinkTimes {
  mtimeMs: number;
  ctimeMs: number;
  isSymbolicLink(): boolean;
}

/** The two calls fileChangedAt makes; tests pass times they choose. */
export interface LinkFs {
  lstat(path: string): Promise<LinkTimes>;
  readlink(path: string): Promise<string>;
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
 * it: such a run is not cached, the safe direction.
 */
export async function fileChangedAt(
  path: string,
  fs: LinkFs = { lstat, readlink },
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
