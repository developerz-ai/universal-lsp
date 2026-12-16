/**
 * Was this exact tree already judged? A squash merge onto the base a pull request was tested
 * against puts on main the tree that PR's CI run checked out, byte for byte, so the push run
 * repeats every lane for the same answer. The PR's run leaves its verdict as an artifact named
 * after the tree's git hash; the push run looks for it here.
 *
 * FAIL-SAFE: the proof is believed only when every link holds, and everything else (no such
 * artifact, a red or unfinished run, an API error) is "not proven", which runs every lane.
 * The links:
 *   commit   GitHub names one merged PR whose merge commit is this commit, from a branch of
 *            this repository: a fork's is run again here
 *   run      the artifact's run is of that PR's last head, from its repository: any branch
 *            can run a workflow that uploads an artifact of any name, so a name alone proves
 *            nothing, and only the PR that was reviewed and merged may speak for its tree
 *   verdict  that run is ci.yml's, for a pull request, finished and green
 */
export const VERIFIED_PREFIX = 'verified-tree-';
export const VERIFIED_WORKFLOW = '.github/workflows/ci.yml';

/** A GET of one GitHub REST path; throws when it does not answer. */
export type Api = (path: string) => Promise<unknown>;

export interface Proof {
  pull: number;
  run: number;
}

interface Pull {
  number: number;
  merged_at: string | null;
  merge_commit_sha: string | null;
  base: { ref: string; repo: { id: number } };
  head: { sha: string; repo: { id: number } | null };
}
interface Artifact {
  name: string;
  expired: boolean;
  workflow_run: { id: number; head_sha: string; head_repository_id: number } | null;
}
interface WorkflowRun {
  path: string;
  event: string;
  status: string;
  conclusion: string | null;
}

/** The PR and run that proved `tree`, the tree of `commit` on main; undefined when none did. */
export async function provenBy(
  api: Api,
  repo: string,
  commit: string,
  tree: string,
): Promise<Proof | undefined> {
  if (!/^[0-9a-f]{40}$/.test(commit) || !/^[0-9a-f]{40}$/.test(tree)) return undefined;
  const pulls = (await api(`repos/${repo}/commits/${commit}/pulls`)) as Pull[];
  const merged = pulls.filter(
    (p) => p.merged_at !== null && p.merge_commit_sha === commit && p.base.ref === 'main',
  );
  const [pull] = merged;
  if (pull === undefined || merged.length > 1) return undefined;
  if (pull.head.repo?.id !== pull.base.repo.id) return undefined;

  const name = `${VERIFIED_PREFIX}${tree}`;
  const { artifacts } = (await api(
    `repos/${repo}/actions/artifacts?name=${name}&per_page=100`,
  )) as { artifacts: Artifact[] };
  for (const { name: found, expired, workflow_run: from } of artifacts) {
    if (found !== name || expired || from === null) continue;
    if (from.head_sha !== pull.head.sha || from.head_repository_id !== pull.base.repo.id) continue;
    const run = (await api(`repos/${repo}/actions/runs/${from.id}`)) as WorkflowRun;
    if (
      run.path === VERIFIED_WORKFLOW &&
      run.event === 'pull_request' &&
      run.status === 'completed' &&
      run.conclusion === 'success'
    )
      return { pull: pull.number, run: from.id };
  }
  return undefined;
}
