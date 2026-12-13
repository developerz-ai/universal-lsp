/** The build trees of a checkout, and when each was last used. It only reads. */
import { closeSync, lstatSync, openSync, readdirSync, readSync, type Stats } from 'node:fs';

export const stat = (path: string): Stats | undefined => lstatSync(path, { throwIfNoEntry: false });
/** The names in `dir`; none when it is missing or a link. */
export const list = (dir: string): string[] =>
  stat(dir)?.isDirectory() ? readdirSync(dir).sort() : [];

/** CMake starts every cache with this line: the directory is a tree it configured. */
const CACHE_HEADER = '# This is the CMakeCache file.';
export function isBuildTree(path: string): boolean {
  const cache = `${path}/CMakeCache.txt`;
  if (!stat(path)?.isDirectory() || !stat(cache)?.isFile()) return false;
  const head = Buffer.alloc(CACHE_HEADER.length);
  let fd: number;
  try {
    fd = openSync(cache, 'r');
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === 'ENOENT') return false; // Cleaned meanwhile.
    throw error;
  }
  try {
    readSync(fd, head);
  } finally {
    closeSync(fd);
  }
  return head.toString() === CACHE_HEADER;
}

/** The entries of build/: the trees CMake configured, and the rest. */
export function buildTrees(repoRoot: string): { trees: string[]; others: string[] } {
  const names = list(`${repoRoot}/build`);
  const trees = names.filter((name) => isBuildTree(`${repoRoot}/build/${name}`));
  return { trees, others: names.filter((name) => !trees.includes(name)) };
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
