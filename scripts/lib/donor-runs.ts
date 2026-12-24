/**
 * Earlier CI runs of one pull request, newest first: their artifacts hold the objects and
 * clang-tidy verdicts that run made (scripts/ci/handover.ts), so a second push compiles what it
 * changed and not all the PR changed. A cancelled run counts: what it finished is as good.
 *
 * Every branch and fork can run the workflow, so a run is this PR's only when its head
 * repository and branch both are, and its commit is one the head still holds: what a force push
 * took away is in no diff and no list of commits, so nobody can have reviewed it. Of 63 pushes to
 * open pull requests before 2026-12-22, 5 were such, and those start from main's caches. And
 * only while the branch has gone into one base (branch-base.ts), and that base is protected: a
 * run compiles the base too, and what a force push took from a stacked one's is reviewed nowhere.
 */
import { type BranchPull, type Graph, onlyEverInto } from './branch-base.ts';
import type { Api } from './verified-tree.ts';

/** Enough to reach past a few runs that were cancelled before they handed anything over. */
export const MAX_DONORS = 4;

/** The pull request that asks. */
export interface Head extends BranchPull {
  /** Is the base the default branch, which takes no force push (scripts/repo-settings.ts)? */
  protectedBase: boolean;
  /** The run that asks. */
  run: number;
  /** Is this commit the head, or an ancestor of it? */
  holds: (sha: string) => Promise<boolean>;
}

export interface DonorRun {
  id: number;
  /** The pull request's head it ran for. */
  sha: string;
  /** Finished, and every lane it planned passed. */
  green: boolean;
}

interface WorkflowRun {
  id: number;
  status: string;
  conclusion: string | null;
  head_sha: string;
  head_branch: string | null;
  head_repository: { id: number } | null;
}

export async function donorRuns(
  api: Api,
  graph: Graph,
  repo: string,
  head: Head,
): Promise<DonorRun[]> {
  if (!head.protectedBase || !(await onlyEverInto(graph, repo, head))) return [];
  const { workflow_runs: runs } = (await api(
    `repos/${repo}/actions/workflows/ci.yml/runs?event=pull_request&per_page=30` +
      `&branch=${encodeURIComponent(head.branch)}`,
  )) as { workflow_runs: WorkflowRun[] };
  const earlier = runs
    .filter(
      (r) =>
        r.id < head.run &&
        r.head_branch === head.branch &&
        r.head_repository?.id === head.repository,
    )
    .sort((a, b) => b.id - a.id);
  const donors: DonorRun[] = [];
  for (const { id, head_sha: sha, status, conclusion } of earlier)
    if (donors.length < MAX_DONORS && (await head.holds(sha)))
      donors.push({ id, sha, green: status === 'completed' && conclusion === 'success' });
  return donors;
}
