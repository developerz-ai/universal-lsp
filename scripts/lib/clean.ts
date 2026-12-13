/**
 * What `bin/dev clean` deletes: whole build trees of this checkout, with everything in
 * them, and its own gate logs. A build tree is a directory under build/ that CMake
 * configured; anything else there is not ours, and the caller names it.
 */
import { readlinkSync, renameSync, rmdirSync, rmSync, type Stats } from 'node:fs';

import { head, isBuildTree, leftover, list, stat } from './build-trees.ts';
import { LOG_HEAD } from './check-log.ts';

export class CleanError extends Error {}

export const DAY_MS = 24 * 60 * 60 * 1000;
/** A tree or a log nobody touched for this long is stale. */
export const STALE_DAYS = 7;

/** Two cleanups at once may both get here: one that is gone already is as good. */
export function removeIfEmpty(dir: string) {
  try {
    rmdirSync(dir);
  } catch (error) {
    if (!['ENOTEMPTY', 'ENOENT'].includes((error as NodeJS.ErrnoException).code ?? '')) throw error;
  }
}

/** The first few of `files`, for a message. */
export const some = (files: string[]) =>
  `${files.slice(0, 5).join(', ')}${files.length > 5 ? ` and ${files.length - 5} more` : ''}`;

/**
 * The path of `build/<name>`, which need not exist. A symlinked `build` is refused: the
 * delete would run inside the link's target, some other checkout's tree. So is a name
 * that is a path: a preset called `../../x` is valid in CMakePresets.json.
 */
export function treePath(repoRoot: string, name: string): string {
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
  return `${root}/${name}`;
}

/** Delete `build/<name>` and everything in it; false when there is no such tree. */
export function removeBuildTree(repoRoot: string, name: string, dry = false): boolean {
  const path = treePath(repoRoot, name);
  const seen = stat(path);
  if (seen === undefined) return false;
  if (!isBuildTree(path)) {
    throw new CleanError(
      `build/${name} holds no CMakeCache.txt that CMake wrote for it, so it may not be a build tree. ` +
        `Look at it, and delete it yourself if nothing in it is needed: ${path}`,
    );
  }
  if (!dry) removeAside(repoRoot, name, path, seen);
  return true;
}

/**
 * Move the tree at `path` aside, look at what was moved, and delete it. What somebody puts
 * at `path` from here on is out of reach, and what they put there since it was `seen` is
 * put back.
 */
export function removeAside(repoRoot: string, name: string, path: string, seen: Stats) {
  const aside = `${repoRoot}/build/.removing-${name}-${process.pid}`;
  renameSync(path, aside);
  const now = stat(aside);
  if (now?.ino !== seen.ino || now.dev !== seen.dev || !isBuildTree(aside, name)) {
    const back = stat(path) === undefined;
    if (back) renameSync(aside, path);
    throw new CleanError(
      `${path} changed while it was about to be deleted. Nothing was deleted: it is in ${back ? path : aside}`,
    );
  }
  try {
    rmSync(aside, { recursive: true, force: true }); // A link goes, never what it leads to.
  } catch (error) {
    throw new CleanError(
      `deleted only a part of build/${name}: ${(error as Error).message}. ` +
        `The rest is in ${aside}: bin/dev clean --stale goes on with it`,
    );
  }
}

/**
 * Finish what a `clean` that was killed left in build/ as `entry`; false when it is gone,
 * or when its process still runs. The move is the claim: of two at once, one gets it.
 */
export function finishLeftover(repoRoot: string, entry: string, dry = false): boolean {
  const path = `${repoRoot}/build/${entry}`;
  const seen = stat(path);
  const left = leftover(path);
  if (seen === undefined || left === null || (left.pid !== process.pid && alive(left.pid)))
    return false;
  try {
    if (!dry) removeAside(repoRoot, left.name, path, seen);
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === 'ENOENT') return false;
    throw error;
  }
  return true;
}

function alive(pid: number): boolean {
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    return (error as NodeJS.ErrnoException).code !== 'ESRCH';
  }
}

/** check-log.ts's names: `<ISO time, dashed>-<pid>.log`. */
const CHECK_LOG = /(?:^|\/)\d{4}-\d\d-\d\dT\d\d-\d\d-\d\d-\d{3}Z-\d+\.log$/;
/** A log bin/check wrote, by its name and its first line. */
export const isGateLog = (path: string): boolean =>
  CHECK_LOG.test(path) && head(path, LOG_HEAD.length) === LOG_HEAD;

/** Whole days since `used`. */
export const daysSince = (used: number) => Math.floor((Date.now() - used) / DAY_MS);

/** Everything in tmp/check, whoever wrote it. */
export const checkLogs = (repoRoot: string): string[] =>
  stat(`${repoRoot}/tmp`)?.isDirectory()
    ? list(`${repoRoot}/tmp/check`).map((name) => `${repoRoot}/tmp/check/${name}`)
    : [];
