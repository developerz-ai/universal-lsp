/** What a caller typed as a path, as the repository names it. */
import { isAbsolute, relative, resolve, sep } from 'node:path';

export class RepoPathError extends Error {}

/**
 * Paths as the caller typed them (`./x`, relative to the directory the command was run from,
 * or absolute) as repo-relative paths. The commands in bin/ go to the checkout's root, so an
 * unnormalized `./engine/x.cpp` matched no subsystem and no formatted directory, and its checks
 * were skipped without a word.
 */
export function repoPaths(given: readonly string[], root: string, cwd: string): string[] {
  return given.map((p) => {
    const rel = relative(root, resolve(cwd, p));
    if (rel === '' || rel.startsWith('..') || isAbsolute(rel))
      throw new RepoPathError(`${p} is outside the checkout ${root}. Fix: pass paths inside it.`);
    return rel.split(sep).join('/');
  });
}
