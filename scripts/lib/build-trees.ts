/** The build trees of a checkout, and when each was last used. It only reads. */
import { closeSync, lstatSync, openSync, readdirSync, readSync, type Stats } from 'node:fs';
import { basename } from 'node:path';

export const stat = (path: string): Stats | undefined => lstatSync(path, { throwIfNoEntry: false });
/** The names in `dir`; none when it is missing or a link. */
export const list = (dir: string): string[] =>
  stat(dir)?.isDirectory() ? readdirSync(dir).sort() : [];

/** The first `bytes` of a file; empty when it is missing, a link or no file. */
export function head(path: string, bytes: number): string {
  if (!stat(path)?.isFile()) return '';
  let fd: number;
  try {
    fd = openSync(path, 'r');
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === 'ENOENT') return ''; // Cleaned meanwhile.
    throw error;
  }
  try {
    const buffer = Buffer.alloc(bytes);
    return buffer.toString('utf8', 0, readSync(fd, buffer));
  } finally {
    closeSync(fd);
  }
}

/** How CMake starts every cache; the rest of the second line is the directory it configured. */
const CACHE_HEADER = '# This is the CMakeCache file.\n# For build in directory: ';
/** Longer than any path a system takes. */
const CACHE_BYTES = 16 * 1024;
/**
 * Whether CMake configured the directory at `path` as `build/<name>`. Only the end of the
 * path it recorded counts: a moved checkout is still to be cleaned. A cache that was copied
 * into somebody's notes names another directory.
 */
export function isBuildTree(path: string, name = basename(path)): boolean {
  if (!stat(path)?.isDirectory()) return false;
  const text = head(`${path}/CMakeCache.txt`, CACHE_BYTES).replaceAll('\r\n', '\n');
  const end = text.indexOf('\n', CACHE_HEADER.length);
  return (
    text.startsWith(CACHE_HEADER) &&
    text.slice(CACHE_HEADER.length, end).split('/').slice(-2).join('/') === `build/${name}`
  );
}

/** Where `clean` moves a tree before it deletes it: `.removing-<name>-<pid>`. */
const ASIDE = /^\.removing-(.+)-(\d+)$/;
/** The tree a `clean` that was killed left behind, or null. */
export function leftover(path: string): { name: string; pid: number } | null {
  const [, name = '', pid] = ASIDE.exec(basename(path)) ?? [];
  return isBuildTree(path, name) ? { name, pid: Number(pid) } : null;
}

/** The entries of build/: the trees CMake configured, those a clean left half deleted, and the rest. */
export function buildTrees(repoRoot: string) {
  const at = (name: string) => `${repoRoot}/build/${name}`;
  const names = list(`${repoRoot}/build`);
  const trees = names.filter((name) => isBuildTree(at(name)));
  const leftovers = names.filter((name) => leftover(at(name)) !== null);
  const others = names.filter((name) => ![...trees, ...leftovers].includes(name));
  return { trees, leftovers, others };
}

export const touched = (...paths: string[]) =>
  Math.max(...paths.map((path) => stat(path)?.mtimeMs ?? 0));

/** When a build tree was last built or tested: ninja appends to its log on every build, ctest rewrites its own on every run. */
export const treeUsed = (path: string): number =>
  touched(
    ...['CMakeCache.txt', 'build.ninja', '.ninja_log', 'Testing/Temporary'].map(
      (sign) => `${path}/${sign}`,
    ),
  );
