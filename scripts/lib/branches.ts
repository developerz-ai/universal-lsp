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
import { run } from './cmd.ts';
import { MAIN_REF, type MergedPr, mergedPrOf } from './worktrees.ts';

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
    '--format=%(refname:short)%00%(objectname)%00%(upstream:track)%00%(worktreepath)',
  );
  if (refs.code !== 0) throw new BranchError(`git for-each-ref failed: ${refs.stderr.trim()}`);
  // No origin/main (a single-branch clone): no ancestry proof, not a failure.
  let problem: string | null = null;
  let mergedNames = new Set<string>();
  if ((await git('rev-parse', '--verify', '--quiet', MAIN_REF)).code !== 0) {
    problem = `${MAIN_REF} does not exist, so no branch is proven merged by ancestry — fix: git fetch origin main`;
  } else {
    // One call for every branch, not a merge-base process per branch.
    const merged = await git(
      'for-each-ref',
      '--merged',
      MAIN_REF,
      '--format=%(refname:short)',
      'refs/heads',
    );
    if (merged.code !== 0)
      throw new BranchError(`git for-each-ref --merged failed: ${merged.stderr.trim()}`);
    mergedNames = new Set(merged.stdout.split('\n').filter(Boolean));
  }
  const branches: JudgedBranch[] = [];
  for (const line of refs.stdout.split('\n').filter(Boolean)) {
    const [name = '', head = '', track = '', worktree = ''] = line.split('\0');
    const branch = {
      name,
      head,
      upstreamGone: track.includes('gone'),
      checkedOut: worktree !== '',
    };
    const facts = {
      merged: mergedNames.has(name),
      mergedPr: mergedPrOf(name, head, mergedPrs),
    };
    branches.push({ branch, verdict: judgeBranch(branch, facts) });
  }
  return { branches, problem };
}

export class BranchError extends Error {}

/** Worktrees whose HEAD is `refs/heads/<name>`, from `git worktree list --porcelain`. */
async function checkedOutIn(repoRoot: string, name: string): Promise<string[]> {
  const list = await run(['git', 'worktree', 'list', '--porcelain'], repoRoot);
  if (list.code !== 0) throw new BranchError(`git worktree list failed: ${list.stderr.trim()}`);
  return list.stdout
    .split('\n\n')
    .filter((block) => block.split('\n').includes(`branch refs/heads/${name}`))
    .map((block) => block.split('\n')[0]?.replace(/^worktree /, '') ?? '');
}

/**
 * A branch deleted just as a worktree checked it out leaves that worktree on a
 * missing ref. Its tip was `approved`, so recreating the ref there restores
 * exactly what the worktree expects. True when it had to.
 */
export async function restoreIfCheckedOut(
  repoRoot: string,
  name: string,
  approved: string,
): Promise<boolean> {
  if ((await checkedOutIn(repoRoot, name)).length === 0) return false;
  // Create-only (old value all zeros): never overwrite a ref someone recreated.
  const res = await run(
    ['git', 'update-ref', `refs/heads/${name}`, approved, '0'.repeat(approved.length)],
    repoRoot,
  );
  if (res.code !== 0) throw new BranchError(`restoring ${name}: ${res.stderr.trim()}`);
  return true;
}

/**
 * Delete `name` only while its tip is still `approved` and no worktree has it
 * checked out. `git branch -D` takes neither condition. `update-ref -d` with
 * the old value is atomic on the tip; checkout cannot be locked against, so it
 * is checked before and after, and a checkout that raced in gets the ref back
 * at the same commit (`restoreIfCheckedOut`).
 */
export async function deleteBranchAt(
  repoRoot: string,
  name: string,
  approved: string,
): Promise<{ deleted: boolean; why: string }> {
  const ref = `refs/heads/${name}`;
  const before = await checkedOutIn(repoRoot, name);
  if (before.length > 0) return { deleted: false, why: `checked out in ${before.join(', ')}` };
  const res = await run(['git', 'update-ref', '-d', ref, approved], repoRoot);
  if (res.code !== 0)
    return {
      deleted: false,
      why: `its tip is no longer ${approved.slice(0, 10)}: ${res.stderr.trim()}`,
    };
  if (await restoreIfCheckedOut(repoRoot, name, approved))
    return { deleted: false, why: 'a worktree checked it out while it was deleted; restored' };
  return { deleted: true, why: '' };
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
            note: `${verdict.why}; was ${branch.head.slice(0, 10)}`,
          }
        : { name: branch.name, removed: false, failed: false, note: res.why },
    );
  }
  return out;
}
