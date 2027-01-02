/**
 * Whether the deep checks hold for the code that a release PR would be merged on, asked before that.
 * They take an hour, and a merge to `main` in that hour makes them void: 1.7 had one, and nobody was
 * told. release.yml asks the same at the tag (ci-passed.ts), where all of them then run again and a red one costs
 * the version.
 */
import { DEEP_CHECK, sameToDeepChecks } from '../release/ci-passed.ts';
import { run } from './cmd.ts';
import { type Deps, PrError, type Repo, read } from './gh.ts';
import { REPO_ROOT } from './git.ts';

/** As GitHub lists the runs of a workflow, the newest first. */
interface DeepRun {
  id: number;
  head_sha: string;
  status: string;
  conclusion: string | null;
}

/** `passed`, `running`: on which commit. `void`: what to tell, and what to do. */
export type DeepVerdict = { passed: string } | { running: string } | { void: string };

/**
 * Of a commit, it and those under it that the deep checks cannot tell from it, as the tag will ask
 * (sameToDeepChecks).
 */
export type SameCode = (sha: string) => Promise<string[]>;

const START = 'gh workflow run deep.yml --ref main, an hour, and this command once more';

const runsOf = async (deps: Deps, repo: Repo, query: string): Promise<DeepRun[]> => {
  const path = `repos/${repo.slug}/actions/workflows/deep.yml/runs?${query}`;
  return (JSON.parse(await read(deps, ['api', path])) as { workflow_runs: DeepRun[] })
    .workflow_runs;
};

/** What came to `main` since its last green run, where nothing of them ran on `sha`. */
async function newerThanChecked(deps: Deps, repo: Repo, sha: string): Promise<string> {
  const [last] = await runsOf(deps, repo, 'branch=main&status=success&per_page=1');
  if (last === undefined) return 'they were never green on main.';
  const path = `repos/${repo.slug}/compare/${last.head_sha}...${sha}`;
  const { commits } = JSON.parse(await read(deps, ['api', path])) as {
    commits: Array<{ sha: string; commit: { message: string } }>;
  };
  const listed = commits.map(
    (one) => `\n   ${one.sha.slice(0, 9)} ${one.commit.message.split('\n')[0]}`,
  );
  return (
    `they were green on ${last.head_sha.slice(0, 9)}, and ${commits.length} commit(s) came to main ` +
    `since:${listed.slice(-10).join('')}\n  `
  );
}

/** What they say of the code at `sha`, a commit of `main`. */
export async function deepVerdict(
  deps: Deps,
  repo: Repo,
  sha: string,
  same: SameCode,
): Promise<DeepVerdict> {
  const runs: DeepRun[] = [];
  for (const commit of await same(sha)) {
    runs.push(...(await runsOf(deps, repo, `head_sha=${commit}&per_page=10`)));
    const green = runs.find(({ conclusion }) => conclusion === 'success');
    if (green) return { passed: green.head_sha };
  }
  const going = runs.find(({ status }) => status !== 'completed');
  if (going) return { running: going.head_sha };
  const [red] = runs;
  const at = sha.slice(0, 9);
  if (red)
    return {
      void:
        `"${DEEP_CHECK}" is ${red.conclusion} on ${red.head_sha.slice(0, 9)}, which this release would ship. ` +
        `Fix: main, or where it was a flake: gh run rerun ${red.id} --failed, and this command once more`,
    };
  return {
    void:
      `nobody ran the deep checks on ${at}, which this release would ship: ` +
      `${await newerThanChecked(deps, repo, sha)} Fix: ${START}`,
  };
}

/** `sameToDeepChecks` in this checkout, which need not have `sha` yet. It changes no ref here. */
export const sameHere: SameCode = async (sha) => {
  const fetch = ['fetch', '--quiet', '--no-tags', '--no-write-fetch-head', 'origin', sha];
  const done = await run(['git', ...fetch], REPO_ROOT);
  if (done.code !== 0) throw new PrError(`git ${fetch.join(' ')}: ${done.stderr.trim()}`);
  try {
    return await sameToDeepChecks(sha);
  } catch (error) {
    throw new PrError((error as Error).message);
  }
};
