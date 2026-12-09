/**
 * Local branches outlive their pull requests: this repo squash-merges, so a
 * merged branch is never an ancestor of main and `git branch -d` refuses it.
 * Agents make one branch per task, so they pile up. `bin/dev doctor` lists the
 * stale ones and `--fix` deletes those whose work is provably on main:
 *
 *   - every commit an ancestor of `origin/main`, or
 *   - the tip is exactly the head commit of a merged pull request (`gh`).
 *
 * A tip that moved on after its merge holds work nowhere else, and a branch
 * checked out in any worktree is in use (scripts/lib/worktrees.ts owns those):
 * both stay. An upstream that is gone with no merge to prove it is reported
 * with the command to run, never deleted.
 */
import { resolve } from 'node:path';

import { run } from './cmd.ts';
import { MAIN_REF, type MergedPr, mainCommit, mergedPrOf } from './worktrees.ts';

export interface Branch {
  name: string;
  head: string;
  upstreamGone: boolean;
  /** Checked out in some worktree, the main checkout included. */
  checkedOut: boolean;
}

export interface BranchFacts {
  merged: boolean;
  mergedPr: number | null;
}

export type BranchVerdict =
  | { stale: false }
  | { stale: true; why: string; removable: true }
  | { stale: true; why: string; removable: false; blocker: string };

export function judgeBranch(b: Branch, facts: BranchFacts): BranchVerdict {
  if (b.name === 'main' || b.checkedOut) return { stale: false };
  if (facts.merged)
    return { stale: true, removable: true, why: `${b.name} is merged into origin/main` };
  if (facts.mergedPr !== null)
    return { stale: true, removable: true, why: `${b.name} merged as PR #${facts.mergedPr}` };
  if (!b.upstreamGone) return { stale: false };
  return {
    stale: true,
    removable: false,
    why: `upstream of ${b.name} is gone`,
    blocker:
      'its tip is on no merged PR and not in origin/main (commits after a merge look like ' +
      `this) — check, then: git branch -D ${b.name}`,
  };
}

export interface JudgedBranch {
  branch: Branch;
  verdict: BranchVerdict;
}

export async function inspectBranches(
  repoRoot: string,
  mergedPrs: MergedPr[] = [],
): Promise<{ branches: JudgedBranch[]; problem: string | null }> {
  const git = (...args: string[]) => run(['git', ...args], repoRoot);
  const refs = await git(
    'for-each-ref',
    'refs/heads',
    '--format=%(refname:short)%00%(objectname)%00%(upstream:track)%00%(worktreepath)%00%(symref)',
  );
  if (refs.code !== 0) throw new BranchError(`git for-each-ref failed: ${refs.stderr.trim()}`);
  // No origin/main (a single-branch clone): no ancestry proof, not a failure.
  let problem: string | null = null;
  // Keyed by name AND commit: proof for one tip never vouches for another.
  let mergedTips = new Set<string>();
  const main = await mainCommit(repoRoot);
  if (main === null) {
    problem = `${MAIN_REF} does not exist, so no branch is proven merged by ancestry — fix: git fetch origin main`;
  } else {
    // One call for every branch, not a merge-base process per branch.
    const merged = await git(
      'for-each-ref',
      '--merged',
      main,
      '--format=%(refname:short)%00%(objectname)',
      'refs/heads',
    );
    if (merged.code !== 0)
      throw new BranchError(`git for-each-ref --merged failed: ${merged.stderr.trim()}`);
    mergedTips = new Set(merged.stdout.split('\n').filter(Boolean));
  }
  const branches: JudgedBranch[] = [];
  for (const line of refs.stdout.split('\n').filter(Boolean)) {
    const [name = '', head = '', track = '', worktree = '', symref = ''] = line.split('\0');
    const branch = {
      name,
      head,
      upstreamGone: track.includes('gone'),
      // A symbolic branch is an alias of another: never a cleanup candidate.
      checkedOut: worktree !== '' || symref !== '',
    };
    const facts = {
      merged: mergedTips.has(`${name}\0${head}`),
      mergedPr: mergedPrOf(name, head, mergedPrs),
    };
    branches.push({ branch, verdict: judgeBranch(branch, facts) });
  }
  return { branches, problem };
}

export class BranchError extends Error {}

/**
 * Why `name` is in use, or null: checked out in a worktree, or the branch an
 * in-progress rebase or bisect in any worktree will return to (those detach
 * HEAD, so the worktree list alone does not show them).
 */
async function inUse(repoRoot: string, name: string): Promise<string | null> {
  const list = await run(['git', 'worktree', 'list', '--porcelain'], repoRoot);
  if (list.code !== 0) throw new BranchError(`git worktree list failed: ${list.stderr.trim()}`);
  const ref = `refs/heads/${name}`;
  for (const block of list.stdout.split('\n\n').filter(Boolean)) {
    const path = block.split('\n')[0]?.replace(/^worktree /, '') ?? '';
    if (block.split('\n').includes(`branch ${ref}`)) return `checked out in ${path}`;
    const gitDir = await run(['git', '-C', path, 'rev-parse', '--absolute-git-dir'], repoRoot);
    if (gitDir.code !== 0) continue;
    const dir = gitDir.stdout.trim();
    for (const [file, what] of [
      ['rebase-merge/head-name', 'a rebase'],
      ['rebase-apply/head-name', 'a rebase'],
      ['BISECT_START', 'a bisect'],
    ] as const) {
      const f = Bun.file(`${dir}/${file}`);
      if (!(await f.exists())) continue;
      const held = (await f.text()).trim();
      if (held === ref || held === name) return `${what} in ${path} is using it`;
    }
    // `rebase --update-refs` moves every branch it lists here when it finishes.
    const updates = Bun.file(`${dir}/rebase-merge/update-refs`);
    if ((await updates.exists()) && (await updates.text()).split('\n').includes(ref))
      return `a rebase in ${path} will update it (--update-refs)`;
  }
  return null;
}

/** Recreate `refs/heads/<name>` at `approved` if a worktree now uses it. True when it had to. */
async function restoreIfInUse(repoRoot: string, name: string, approved: string): Promise<boolean> {
  if ((await inUse(repoRoot, name)) === null) return false;
  // Create-only (old value all zeros): never overwrite a ref someone recreated.
  const res = await run(
    ['git', 'update-ref', `refs/heads/${name}`, approved, '0'.repeat(approved.length)],
    repoRoot,
  );
  if (res.code !== 0) throw new BranchError(`restoring ${name}: ${res.stderr.trim()}`);
  return true;
}

/**
 * Delete `name` only while its tip is still `approved` and nothing uses it.
 * `git branch -D` takes neither condition. `update-ref --no-deref -d` with the
 * old value is atomic on the tip and never follows a symbolic ref to its
 * target. Use cannot be locked against, so it is checked before and after, and
 * a checkout that raced in gets the ref back at the same commit.
 * `hooks.beforeDelete` exists for the test that drives that race.
 */
export async function deleteBranchAt(
  repoRoot: string,
  name: string,
  approved: string,
  hooks: { beforeDelete?: () => Promise<void> } = {},
): Promise<{ deleted: boolean; why: string }> {
  const ref = `refs/heads/${name}`;
  const symref = await run(['git', 'symbolic-ref', '--quiet', ref], repoRoot);
  if (symref.code === 0)
    return { deleted: false, why: `it is a symbolic ref to ${symref.stdout.trim()}` };
  const busy = await inUse(repoRoot, name);
  if (busy !== null) return { deleted: false, why: busy };
  // keepReflogOnly reads the files backend's reflog (both sides of each entry);
  // under any other backend what the reflog reaches cannot be verified.
  const storage = await run(['git', 'config', '--get', 'extensions.refStorage'], repoRoot);
  const backend = storage.stdout.trim().toLowerCase() || 'files';
  if (backend !== 'files')
    return {
      deleted: false,
      why: `its reflog lives in the ${backend} ref backend, which doctor cannot read to keep reflog-only commits: delete it by hand after \`git reflog ${name}\``,
    };
  await hooks.beforeDelete?.();
  const kept = await keepReflogOnly(repoRoot, name);
  const res = await run(['git', 'update-ref', '--no-deref', '-d', ref, approved], repoRoot);
  if (res.code !== 0)
    return {
      deleted: false,
      why: `its tip is no longer ${approved.slice(0, 10)}: ${res.stderr.trim()}`,
    };
  if (await restoreIfInUse(repoRoot, name, approved))
    return { deleted: false, why: 'a worktree took it while it was being deleted; restored' };
  return {
    deleted: true,
    why: kept.length ? `commits only its reflog reached are kept: ${kept.join(', ')}` : '',
  };
}

/**
 * Deleting a branch deletes its reflog, and commits only that reflog still
 * reaches (work reset away after the merge) become garbage. Each such commit
 * gets `refs/recovered/<name>/<short sha>` first. Both sides of every entry
 * count: once the entry that moved to a commit expires, the later entry that
 * moved away from it is the only one naming it. Three git processes however
 * long the reflog. Returns the refs written.
 */
async function keepReflogOnly(repoRoot: string, name: string): Promise<string[]> {
  const ref = `refs/heads/${name}`;
  const path = await run(['git', 'rev-parse', '--git-path', `logs/${ref}`], repoRoot);
  if (path.code !== 0)
    throw new BranchError(`locating the reflog of ${ref}: ${path.stderr.trim()}`);
  const file = Bun.file(resolve(repoRoot, path.stdout.trim()));
  if (!(await file.exists())) return [];
  const named = new Set<string>();
  for (const line of (await file.text()).split('\n'))
    for (const sha of line.split(' ', 2))
      if (/^[0-9a-f]{40,64}$/.test(sha) && !/^0+$/.test(sha)) named.add(sha);
  if (!named.size) return [];
  // Commits gc already took cannot be kept, and would make rev-list fail.
  const probe = await run(
    ['git', 'cat-file', '--batch-check=%(objectname) %(objecttype)'],
    repoRoot,
    undefined,
    `${[...named].join('\n')}\n`,
  );
  if (probe.code !== 0)
    throw new BranchError(`probing the reflog of ${ref}: ${probe.stderr.trim()}`);
  const present = probe.stdout
    .split('\n')
    .map((l) => l.split(' '))
    .filter(([, type]) => type === 'commit')
    .map(([sha]) => sha as string);
  if (!present.length) return [];
  // Reachable from any other ref (this branch excluded) means nothing to keep.
  const orphans = await run(
    ['git', 'rev-list', ...present, '--not', `--exclude=${ref}`, '--all'],
    repoRoot,
  );
  if (orphans.code !== 0)
    throw new BranchError(`walking the reflog of ${ref}: ${orphans.stderr.trim()}`);
  const unreached = new Set(orphans.stdout.split('\n').filter(Boolean));
  const keep = present.filter((sha) => unreached.has(sha));
  if (!keep.length) return [];
  const refs = keep.map((sha) => `refs/recovered/${name}/${sha.slice(0, 12)}`);
  const tx = keep.map((sha, i) => `update ${refs[i]} ${sha}\n`).join('');
  const res = await run(['git', 'update-ref', '--stdin'], repoRoot, undefined, tx);
  if (res.code !== 0) throw new BranchError(`keeping ${keep.join(', ')}: ${res.stderr.trim()}`);
  return refs;
}

export interface Pruned {
  name: string;
  removed: boolean;
  note: string;
  failed: boolean;
}

/** Delete the removable stale branches, each judged again first; report every stale one. */
export async function pruneBranches(
  repoRoot: string,
  judged: JudgedBranch[],
  mergedPrs: MergedPr[] = [],
): Promise<Pruned[]> {
  const now = new Map(
    (await inspectBranches(repoRoot, mergedPrs)).branches.map((j) => [j.branch.name, j]),
  );
  const out: Pruned[] = [];
  for (const { branch, verdict: reported } of judged) {
    if (!reported.stale) continue;
    const current = now.get(branch.name);
    const verdict = current?.verdict;
    if (!verdict?.stale || current.branch.head !== branch.head) {
      out.push({
        name: branch.name,
        removed: false,
        failed: false,
        note: 'changed since it was judged',
      });
      continue;
    }
    if (!verdict.removable) {
      out.push({ name: branch.name, removed: false, failed: false, note: verdict.blocker });
      continue;
    }
    // At the judged tip only: a squash-merged tip is not an ancestor of main
    // (so `git branch -d` refuses it), and -D would take whatever the tip is now.
    const res = await deleteBranchAt(repoRoot, branch.name, branch.head);
    out.push(
      res.deleted
        ? {
            name: branch.name,
            removed: true,
            failed: false,
            note: `${verdict.why}; was ${branch.head.slice(0, 10)}${res.why ? `; ${res.why}` : ''}`,
          }
        : { name: branch.name, removed: false, failed: false, note: res.why },
    );
  }
  return out;
}
