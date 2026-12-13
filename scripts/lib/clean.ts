/**
 * What `bin/dev clean` may delete: build trees of this checkout, its own gate logs,
 * and what killed C++ tests left in the temp directory. Each is recognised by what
 * its maker wrote, never by its place alone: a note somebody saved under build/ or
 * tmp/ is not ours.
 */
import {
  closeSync,
  lstatSync,
  openSync,
  readdirSync,
  readlinkSync,
  readSync,
  rmSync,
  type Stats,
} from 'node:fs';

export class CleanError extends Error {}

export const DAY_MS = 24 * 60 * 60 * 1000;
/** A tree or a log nobody touched for this long is stale. */
export const STALE_DAYS = 7;

const stat = (path: string): Stats | undefined => lstatSync(path, { throwIfNoEntry: false });
const list = (dir: string): string[] => (stat(dir)?.isDirectory() ? readdirSync(dir).sort() : []);

/** CMake starts every cache with this line: the directory is a tree it configured. */
const CACHE_HEADER = '# This is the CMakeCache file.';
export function isBuildTree(path: string): boolean {
  const cache = `${path}/CMakeCache.txt`;
  if (!stat(path)?.isDirectory() || !stat(cache)?.isFile()) return false;
  const head = Buffer.alloc(CACHE_HEADER.length);
  const fd = openSync(cache, 'r');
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

/**
 * Remove `build/<name>` under `repoRoot`; `dry` only says whether it would. Returns
 * false when it was already absent.
 *
 * A symlinked `build` is refused: the recursive delete would run inside the link's
 * target, which is some other checkout's tree. A name that is a path is refused
 * here, at the delete: a preset called `../../x` is valid in CMakePresets.json and
 * would be a recursive delete outside this checkout.
 */
export function removeBuildTree(repoRoot: string, name: string, dry = false): boolean {
  if (name === '' || name === '.' || name === '..' || /[/\\]/.test(name)) {
    throw new CleanError(
      `"${name}" is not the name of a directory under build/: a preset name must be one ` +
        'directory name, with no path separator. Fix its name in CMakePresets.json.',
    );
  }
  const root = `${repoRoot}/build`;
  if (stat(root)?.isSymbolicLink()) {
    throw new CleanError(
      `build is a symlink to ${readlinkSync(root)}, so removing build/${name} would delete ` +
        'inside that directory. Remove the link (rm build), or clean from the checkout that owns it.',
    );
  }
  const path = `${root}/${name}`;
  if (stat(path) === undefined) return false;
  if (!isBuildTree(path)) {
    throw new CleanError(
      `build/${name} holds no CMakeCache.txt that CMake wrote, so it may not be a build tree. ` +
        `Look at it, and delete it yourself if nothing in it is needed: ${path}`,
    );
  }
  if (!dry) rmSync(path, { recursive: true, force: true });
  return true;
}

export interface Stale {
  kind: 'tree' | 'log' | 'test directory';
  path: string;
  days: number;
}

/** check-log.ts's names: `<ISO time, dashed>-<pid>.log`. */
export const CHECK_LOG = /^\d{4}-\d\d-\d\dT\d\d-\d\d-\d\d-\d{3}Z-\d+\.log$/;
/** tests/engine/core/temp_dir.hpp: `ulsp_test_<test>_<random>`, owner-only. */
export const TEST_DIR = /^ulsp_test_\w+_\d+$/;

const touched = (...paths: string[]) => Math.max(...paths.map((path) => stat(path)?.mtimeMs ?? 0));

/** When a build tree was last built or tested: ninja appends to its log on every build, ctest rewrites its own on every run. */
export const treeUsed = (path: string): number =>
  touched(
    ...['CMakeCache.txt', 'build.ninja', '.ninja_log', 'Testing/Temporary'].map(
      (sign) => `${path}/${sign}`,
    ),
  );

/** The newest change to a directory or an entry of it. */
export const lastTouched = (path: string): number =>
  touched(path, ...list(path).map((entry) => `${path}/${entry}`));

/** The build trees and gate logs unused for a week, and the test directories left for a day. */
export function findStale(repoRoot: string, temp: string, now: number = Date.now()): Stale[] {
  const days = (used: number) => Math.floor((now - used) / DAY_MS);
  const found: Stale[] = [];
  if (!stat(`${repoRoot}/build`)?.isSymbolicLink()) {
    for (const name of buildTrees(repoRoot).trees) {
      const path = `${repoRoot}/build/${name}`;
      found.push({ kind: 'tree', path, days: days(treeUsed(path)) });
    }
  }
  const logs = `${repoRoot}/tmp/check`;
  for (const name of stat(`${repoRoot}/tmp`)?.isDirectory() ? list(logs) : []) {
    const path = `${logs}/${name}`;
    if (CHECK_LOG.test(name) && stat(path)?.isFile())
      found.push({ kind: 'log', path, days: days(touched(path)) });
  }
  const mine = process.getuid?.();
  for (const name of list(temp)) {
    if (!TEST_DIR.test(name)) continue;
    const path = `${temp}/${name}`;
    const at = stat(path);
    if (!at?.isDirectory() || at.uid !== mine || (at.mode & 0o077) !== 0) continue;
    found.push({ kind: 'test directory', path, days: days(lastTouched(path)) });
  }
  return found.filter(({ kind, days }) => days >= (kind === 'test directory' ? 1 : STALE_DAYS));
}
