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
 */
export function removeBuildTree(repoRoot: string, rel: string): boolean {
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
