/**
 * Earlier CI runs of one pull request, newest first: their artifacts hold the objects and
 * clang-tidy verdicts that run made (scripts/ci/handover.ts), so a second push compiles what it
 * changed and not all the PR changed. A cancelled run counts: what it finished is as good.
 *
 * Every branch and fork can run the workflow, so a run is this PR's only when its head
 * repository and branch both are.
 */
import type { Api } from './verified-tree.ts';

/** Enough to reach past a few runs that were cancelled before they handed anything over. */
export const MAX_DONORS = 4;

export interface Head {
  branch: string;
  repository: number;
  /** The run that asks. */
  run: number;
}

interface WorkflowRun {
  id: number;
  head_branch: string | null;
  head_repository: { id: number } | null;
}

export async function donorRuns(api: Api, repo: string, head: Head): Promise<number[]> {
  const { workflow_runs: runs } = (await api(
    `repos/${repo}/actions/workflows/ci.yml/runs?event=pull_request&per_page=30` +
      `&branch=${encodeURIComponent(head.branch)}`,
  )) as { workflow_runs: WorkflowRun[] };
  return runs
    .filter(
      (r) =>
        r.id < head.run &&
        r.head_branch === head.branch &&
        r.head_repository?.id === head.repository,
    )
    .map((r) => r.id)
    .sort((a, b) => b - a)
    .slice(0, MAX_DONORS);
}
