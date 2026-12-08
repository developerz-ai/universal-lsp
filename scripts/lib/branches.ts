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
import { type MergedPr, mergedPrOf } from './worktrees.ts';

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
): Promise<JudgedBranch[]> {
  const git = (...args: string[]) => run(['git', ...args], repoRoot);
  const refs = await git(
    'for-each-ref',
    'refs/heads',
    '--format=%(refname:short)%00%(objectname)%00%(upstream:track)%00%(worktreepath)',
  );
  if (refs.code !== 0) throw new BranchError(`git for-each-ref failed: ${refs.stderr.trim()}`);
  const judged: JudgedBranch[] = [];
  for (const line of refs.stdout.split('\n').filter(Boolean)) {
    const [name = '', head = '', track = '', worktree = ''] = line.split('\0');
    const branch = {
      name,
      head,
      upstreamGone: track.includes('gone'),
      checkedOut: worktree !== '',
    };
    const facts = {
      merged: (await git('merge-base', '--is-ancestor', head, 'origin/main')).code === 0,
      mergedPr: mergedPrOf(name, head, mergedPrs),
    };
    judged.push({ branch, verdict: judgeBranch(branch, facts) });
  }
  return judged;
}

export class BranchError extends Error {}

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
  const now = new Map((await inspectBranches(repoRoot, mergedPrs)).map((j) => [j.branch.name, j]));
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
    // -D: a squash-merged tip is not an ancestor of main, so -d would refuse it.
    const res = await run(['git', 'branch', '-D', branch.name], repoRoot);
    out.push(
      res.code === 0
        ? {
            name: branch.name,
            removed: true,
            failed: false,
            note: `${verdict.why}; was ${branch.head.slice(0, 10)}`,
          }
        : {
            name: branch.name,
            removed: false,
            failed: true,
            note: `git branch -D exited ${res.code}: ${res.stderr.trim()}`,
          },
    );
  }
  return out;
}
