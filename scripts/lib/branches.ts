/** Report stale local branches. Branch refs and reflogs belong to Git and its users. */
import { run } from './cmd.ts';
import {
  listWorktrees,
  MAIN_REF,
  type MergedPr,
  mainCommit,
  mergedPrOf,
  NO_PR,
  type PrFacts,
} from './worktrees.ts';

export interface Branch {
  name: string;
  head: string;
  upstreamGone: boolean;
  /** Checked out in some worktree, the main checkout included. */
  checkedOut: boolean;
}

export interface BranchFacts extends PrFacts {
  merged: boolean;
}

export type BranchVerdict = { stale: false } | { stale: true; why: string };

export function judgeBranch(b: Branch, facts: BranchFacts): BranchVerdict {
  if (b.name === 'main' || b.checkedOut) return { stale: false };
  if (facts.merged) return { stale: true, why: `${b.name} is merged into origin/main` };
  if (facts.mergedPr !== null)
    return { stale: true, why: `${b.name} merged as PR #${facts.mergedPr}` };
  if (facts.partOfPr !== null)
    return {
      stale: true,
      why: `${b.name} is part of merged PR #${facts.partOfPr}; review its commits`,
    };
  if (b.upstreamGone)
    return { stale: true, why: `upstream of ${b.name} is gone; review its commits` };
  return { stale: false };
}

export interface JudgedBranch {
  branch: Branch;
  verdict: BranchVerdict;
}

export async function inspectBranches(
  repoRoot: string,
  mergedPrs: MergedPr[] = [],
): Promise<{ branches: JudgedBranch[]; problem: string | null }> {
  const git = (...args: string[]) => run(['git', '--no-replace-objects', ...args], repoRoot);
  const checkedOut = new Set((await listWorktrees(repoRoot)).map(({ branch }) => branch));
  const refs = await git(
    'for-each-ref',
    'refs/heads',
    '--format=%(refname)%00%(objectname)%00%(upstream:track)%00%(symref)',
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
      '--format=%(refname)%00%(objectname)',
      'refs/heads',
    );
    if (merged.code !== 0)
      throw new BranchError(`git for-each-ref --merged failed: ${merged.stderr.trim()}`);
    mergedTips = new Set(merged.stdout.split('\n').filter(Boolean));
  }
  const branches: JudgedBranch[] = [];
  for (const line of refs.stdout.split('\n').filter(Boolean)) {
    const [ref = '', head = '', track = '', symref = ''] = line.split('\0');
    const name = ref.slice('refs/heads/'.length);
    const branch = {
      name,
      head,
      upstreamGone: track.includes('gone'),
      // A symbolic branch is an alias of another: never a cleanup candidate.
      checkedOut: checkedOut.has(name) || symref !== '',
    };
    const merged = mergedTips.has(`${ref}\0${head}`);
    const facts = {
      merged,
      ...(merged ? NO_PR : await mergedPrOf(repoRoot, main, name, head, mergedPrs)),
    };
    branches.push({ branch, verdict: judgeBranch(branch, facts) });
  }
  return { branches, problem };
}

export class BranchError extends Error {}
