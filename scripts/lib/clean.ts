/** Delete a build tree for `bin/dev clean`, and only a build tree of this checkout. */
import { lstatSync, readlinkSync, rmSync } from 'node:fs';

export class CleanError extends Error {}

/**
 * Remove `rel` — `build`, or `build/<preset>` — under `repoRoot`. Returns false
 * when it was already absent.
 *
 * A symlinked `build` is refused for a preset: the recursive delete would run
 * inside the link's target, which is some other checkout's tree. `build` itself
 * is safe either way — removing a link removes the link.
 *
 * Anything else is refused here, at the delete: a preset called `../../x` is a
 * valid name in CMakePresets.json and a recursive delete outside this checkout.
 */
export function removeBuildTree(repoRoot: string, rel: string): boolean {
  const preset = /^build(?:\/([^/\\]+))?$/.exec(rel)?.[1];
  if ((rel !== 'build' && preset === undefined) || preset === '.' || preset === '..') {
    throw new CleanError(
      `"${rel}" is not build or build/<preset> — a preset name must be one directory name, ` +
        'with no path separator. Fix its name in CMakePresets.json.',
    );
  }
  const root = `${repoRoot}/build`;
  if (rel !== 'build' && lstatSync(root, { throwIfNoEntry: false })?.isSymbolicLink()) {
    throw new CleanError(
      `build is a symlink to ${readlinkSync(root)}, so removing ${rel}/ would delete inside ` +
        'that directory. Remove the link (rm build), or clean from the checkout that owns it.',
    );
  }
  const path = `${repoRoot}/${rel}`;
  if (lstatSync(path, { throwIfNoEntry: false }) === undefined) return false;
  rmSync(path, { recursive: true, force: true });
  return true;
}
