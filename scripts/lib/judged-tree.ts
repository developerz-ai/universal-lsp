/**
 * What of a pull request's tree did an earlier push of it already prove? A run whose lanes all
 * passed leaves the tree it checked out as an artifact, named after that tree and the base it
 * merged into (verified-tree.ts). Over the same base, the next push differs from that tree by what
 * was pushed since, so only that asks for lanes (ci-plan.ts). Replayed over 73 pushes that built
 * something (2026-12-19 to 24): 25 needed fewer. 24 had a Windows cell and 22 a macOS one for code
 * that an earlier push had shown them already, and 2 had nothing left to build.
 *
 * EXACT, NOT BY NAME: the judged tree is made here again, by merging that push's commit into the
 * base, and is believed only when it has the hash the run wrote down. So whatever differs from it
 * is in the list, a file the merge itself changed too.
 *
 * It holds from push to push: a run that judged only what was new stood on a green run itself,
 * over the same base. Once main moves on, the base is another one and the whole change counts.
 *
 * FAIL-SAFE like verified-tree.ts: no such run, tree or answer is "nothing judged".
 */
import type { DonorRun } from './donor-runs.ts';
import { type Api, VERIFIED_PREFIX } from './verified-tree.ts';

export interface Judged {
  run: number;
  tree: string;
}

/**
 * The newest of `runs` (donor-runs.ts: this pull request's own, of commits its head still holds)
 * that passed over `base`. `merged` is the tree of a commit merged into the base, undefined when
 * the merge has conflicts.
 */
export async function judgedTree(
  api: Api,
  repo: string,
  base: string,
  runs: readonly DonorRun[],
  merged: (sha: string) => Promise<string | undefined>,
): Promise<Judged | undefined> {
  if (!/^[0-9a-f]{40}$/.test(base)) return undefined;
  for (const { id, sha, green } of runs) {
    if (!green) continue;
    const tree = await merged(sha);
    if (tree === undefined) continue;
    const name = `${VERIFIED_PREFIX}${tree}-${base}`;
    const { artifacts } = (await api(
      `repos/${repo}/actions/runs/${id}/artifacts?name=${name}&per_page=100`,
    )) as { artifacts: Array<{ name: string }> };
    if (artifacts.some((artifact) => artifact.name === name)) return { run: id, tree };
  }
  return undefined;
}
