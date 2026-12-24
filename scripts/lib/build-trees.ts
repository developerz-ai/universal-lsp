/** The build trees of a checkout, and when each was last used. It only reads. */
import {
  closeSync,
  lstatSync,
  openSync,
  readdirSync,
  readSync,
  realpathSync,
  type Stats,
} from 'node:fs';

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
/** The directory CMake recorded in the cache at `path`; null when that is no CMake cache. */
export function configuredAs(path: string): string | null {
  if (!stat(path)?.isDirectory()) return null;
  const text = head(`${path}/CMakeCache.txt`, CACHE_BYTES).replaceAll('\r\n', '\n');
  const end = text.indexOf('\n', CACHE_HEADER.length);
  return text.startsWith(CACHE_HEADER) && end > 0 ? text.slice(CACHE_HEADER.length, end) : null;
}
/** Whether CMake configured the directory at `path`, and did it there: a copy or a moved one is not. */
export function isBuildTree(path: string): boolean {
  const dir = configuredAs(path);
  return (
    dir !== null &&
    stat(dir)?.isDirectory() === true && // A link by the recorded name is not the tree.
    realpathSync(dir) === realpathSync(path)
  );
}

/** Where `clean` moves a tree before it deletes it. One that is still there was not finished. */
export const ASIDE = '.removing-';

/**
 * The entries of build/: the trees CMake configured there, the `strays` (trees configured
 * elsewhere, and what a killed clean left), and the rest.
 */
export function buildTrees(repoRoot: string) {
  const found = { trees: [] as string[], strays: [] as string[], others: [] as string[] };
  for (const name of list(`${repoRoot}/build`)) {
    const path = `${repoRoot}/build/${name}`;
    const unfinished = name.startsWith(ASIDE) && stat(path)?.isDirectory() === true;
    if (isBuildTree(path)) found.trees.push(name);
    else if (unfinished || configuredAs(path) !== null) found.strays.push(name);
    else found.others.push(name);
  }
  return found;
}

export const touched = (...paths: string[]) =>
  Math.max(...paths.map((path) => stat(path)?.mtimeMs ?? 0));

/**
 * When a build tree was last built or tested: ninja appends to its log on every build,
 * scripts/ctest.ts writes a file anew in `Testing` on every run, and ctest in `Testing/Temporary`.
 */
export const treeUsed = (path: string): number =>
  touched(
    ...['CMakeCache.txt', 'build.ninja', '.ninja_log', 'Testing', 'Testing/Temporary'].map(
      (sign) => `${path}/${sign}`,
    ),
  );
