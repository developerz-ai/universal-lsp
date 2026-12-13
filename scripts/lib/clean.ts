/**
 * What `bin/dev clean` deletes: whole build trees of this checkout, with everything in
 * them, and its own gate logs. A build tree is a directory under build/ that CMake
 * configured; anything else there is not ours, and the caller names it.
 */
import { readlinkSync, rmdirSync, rmSync } from 'node:fs';

import { head, isBuildTree, list, stat } from './build-trees.ts';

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
  if (stat(path) === undefined) return false;
  if (!isBuildTree(path)) {
    throw new CleanError(
      `build/${name} holds no CMakeCache.txt that CMake wrote, so it may not be a build tree. ` +
        `Look at it, and delete it yourself if nothing in it is needed: ${path}`,
    );
  }
  if (dry) return true;
  // The cache goes last: without it an interrupted delete would leave a tree nobody knows.
  for (const entry of list(path))
    if (entry !== 'CMakeCache.txt') rmSync(`${path}/${entry}`, { recursive: true, force: true });
  rmSync(path, { recursive: true, force: true });
  return true;
}

/** check-log.ts's names: `<ISO time, dashed>-<pid>.log`. */
const CHECK_LOG = /(?:^|\/)\d{4}-\d\d-\d\dT\d\d-\d\d-\d\d-\d{3}Z-\d+\.log$/;
/** The two lines every gate log starts with (scripts/check.ts): the selection and the budget. */
const LOG_HEADER =
  /^(?:full gate|files: [^\n]+|changed: \d+ file\(s\) → [^\n]+)(?:, from '[^\n]+)?\nmemory budget \d+ MiB \(/;
/** `files:` names every file it was given. */
const LOG_HEADER_BYTES = 64 * 1024;
/** A log bin/check wrote, by its name and its first lines. */
export const isGateLog = (path: string): boolean =>
  CHECK_LOG.test(path) && LOG_HEADER.test(head(path, LOG_HEADER_BYTES));

/** Whole days since `used`. */
export const daysSince = (used: number) => Math.floor((Date.now() - used) / DAY_MS);

/** Everything in tmp/check, whoever wrote it. */
export const checkLogs = (repoRoot: string): string[] =>
  stat(`${repoRoot}/tmp`)?.isDirectory()
    ? list(`${repoRoot}/tmp/check`).map((name) => `${repoRoot}/tmp/check/${name}`)
    : [];
