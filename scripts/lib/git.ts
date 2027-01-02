/** Git reads. Writes stay with the human/coordinator — scripts never commit. */
import { readFileSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

import { UNKNOWN_BASE } from './affected.ts';
import { run } from './cmd.ts';

export { UNKNOWN_BASE };

// fileURLToPath, not `.pathname`: on Windows that is `/D:/…`, which no file API
// accepts, and the release scripts run on a Windows runner.
export const REPO_ROOT = fileURLToPath(new URL('../..', import.meta.url)).replace(/[\\/]$/, '');

/** The checkout that `root` is a worktree of; `root` itself when it is none. */
export function mainCheckout(root: string): string {
  let link = '';
  try {
    link = readFileSync(join(root, '.git'), 'utf8');
  } catch {
    return root; // A directory, or no checkout at all.
  }
  const [, git] = /^gitdir: (.+?)[\\/]worktrees[\\/][^\\/]+\s*$/.exec(link) ?? [];
  return git !== undefined && basename(git) === '.git' ? dirname(resolve(root, git)) : root;
}

/**
 * Files changed versus the merge base, INCLUDING uncommitted and untracked work.
 * An agent works uncommitted by definition; a detector that only sees commits
 * reports "nothing changed" for the state it is actually being asked about.
 *
 * FAILS CLOSED. If the base ref does not resolve — a first push, where
 * `github.event.before` is all zeros, a shallow clone, a missing remote — this
 * returns `[UNKNOWN_BASE]` rather than an empty list. Empty means "nothing
 * changed", which downstream reads as "skip the build", and CI then reports
 * green over a build it never ran. Under-detection is the dangerous direction:
 * nothing errors.
 */
export async function changedFiles(baseRef = 'origin/main', root = REPO_ROOT): Promise<string[]> {
  const merged = new Set<string>();
  const add = (out: string) => {
    for (const path of splitPaths(out)) merged.add(path);
  };

  const resolvable =
    Boolean(baseRef) &&
    !/^0{7,40}$/.test(baseRef) &&
    (await run(['git', 'rev-parse', '--verify', '--quiet', `${baseRef}^{commit}`], root)).code ===
      0;

  if (!resolvable) return [UNKNOWN_BASE];

  // --no-renames: a rename is a delete plus an add. Reported as the new path
  // alone, whatever still includes the old one is never looked at.
  const base = await run(
    ['git', 'diff', '-z', '--no-renames', '--name-only', `${baseRef}...`],
    root,
  );
  if (base.code !== 0) return [UNKNOWN_BASE];
  add(base.stdout);

  // Nor are these two skipped: without them what nobody committed yet is checked by nothing.
  for (const argv of [
    ['diff', '-z', '--no-renames', '--name-only', 'HEAD'],
    ['ls-files', '-z', '--others', '--exclude-standard'],
  ]) {
    const local = await run(['git', ...argv], root);
    if (local.code !== 0) return [UNKNOWN_BASE];
    add(local.stdout);
  }

  return [...merged].sort();
}

/** Files that differ between two trees, a rename as both its paths. `[UNKNOWN_BASE]` when git cannot say. */
export async function filesBetween(from: string, to: string, root = REPO_ROOT): Promise<string[]> {
  const diff = await run(['git', 'diff', '-z', '--no-renames', '--name-only', from, to], root);
  return diff.code === 0 ? splitPaths(diff.stdout).sort() : [UNKNOWN_BASE];
}

/** The tree that merging `commit` into `base` gives; undefined for one with conflicts. */
export async function mergedTree(
  base: string,
  commit: string,
  root = REPO_ROOT,
): Promise<string | undefined> {
  const merge = await run(['git', 'merge-tree', '--write-tree', base, commit], root);
  return merge.code === 0 ? merge.stdout.trim() : undefined;
}

/**
 * NUL-delimited (`-z`) output, split. Without `-z` git C-quotes any path with a
 * non-ASCII byte, and the quoted form matches no prefix and no extension.
 */
const splitPaths = (out: string) => out.split('\0').filter(Boolean);

export class GitListError extends Error {
  constructor(code: number, stderr: string) {
    super(`git ls-files exited ${code}: ${stderr.trim()}`);
    this.name = 'GitListError';
  }
}

/** Every tracked and untracked-but-not-ignored path. A just-written file is not in the index. */
export async function workingTreeFiles(root = REPO_ROOT): Promise<string[]> {
  const res = await run(
    ['git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard'],
    root,
  );
  if (res.code !== 0) throw new GitListError(res.code, res.stderr);
  return [...new Set(splitPaths(res.stdout))].sort();
}

/** The text of each of `paths` in commit `ref`; undefined for one that is not there. */
export async function filesAt(
  ref: string,
  paths: readonly string[],
  root = REPO_ROOT,
): Promise<(path: string) => string | undefined> {
  const files = new Map<string, string>();
  for (const path of paths) {
    const shown = await run(['git', 'show', `${ref}:${path}`], root);
    if (shown.code === 0) files.set(path, shown.stdout);
  }
  return (path) => files.get(path);
}

export async function trackedFiles(globs: string[] = [], root = REPO_ROOT): Promise<string[]> {
  const res = await run(['git', 'ls-files', '-z', ...globs], root);
  if (res.code !== 0) throw new GitListError(res.code, res.stderr);
  return splitPaths(res.stdout);
}
