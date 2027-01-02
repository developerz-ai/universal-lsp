/**
 * A pull request on a fake GitHub, for the tests of bin/pr: `github(world)` answers
 * every gh call bin/pr makes from the state the test sets.
 */
import type { Repo } from './gh.ts';
import { type Answer, graphqlWith } from './gh-fake.ts';

export const REPO: Repo = { owner: 'acme', name: 'widget', slug: 'acme/widget' };
export const HEAD = 'a'.repeat(40);
export const OTHER = 'b'.repeat(40);
/** The commit of main that the pull request is on. */
export const BASE = 'c'.repeat(40);

export const run = (name: string, conclusion: string | null = 'success', status = 'completed') => ({
  __typename: 'CheckRun',
  name,
  status: status.toUpperCase(),
  conclusion: conclusion?.toUpperCase() ?? null,
});
export const GREEN = [run('Build'), run('developerz.ai review'), run('Aggregate CI')];

export interface World {
  head?: string;
  branch?: string;
  /** How many commits its base has that it has not. */
  behind?: number;
  /** The runs of deep.yml: of BASE, or of a commit under it that main had before. */
  deep?: Array<{ head_sha: string; status: string; conclusion: string | null }>;
  mergeState?: string;
  checks?: unknown[];
  threads?: Array<{ id: string; resolved?: boolean }>;
  /** The title of the review's check: why there was none. */
  reviewTitle?: string;
  reviews?: Array<{ commit_id: string; state: string; body: string; user: { login: string } }>;
  runs?: unknown[];
  jobs?: Record<string, unknown[]>;
  log?: string;
}

/** gh as GitHub would answer it, for a PR whose state `world` (or a function per poll) holds. */
export function github(world: World | (() => World)) {
  return (args: string[]): Answer => {
    const w = typeof world === 'function' ? world() : world;
    const joined = args.join(' ');
    if (joined.startsWith('repo view')) return 'acme/widget\n';
    if (joined.startsWith('pr view') && joined.includes('statusCheckRollup'))
      return {
        state: 'OPEN',
        headRefOid: w.head ?? HEAD,
        headRefName: w.branch ?? 'fix/a',
        baseRefName: 'main',
        mergeStateStatus: w.mergeState ?? 'CLEAN',
        statusCheckRollup: w.checks ?? GREEN,
      };
    if (joined.includes(`/compare/${w.head ?? HEAD}...main`))
      return { ahead_by: w.behind ?? 0, merge_base_commit: { sha: BASE } };
    if (joined.includes('/workflows/deep.yml/runs?')) {
      const sha = /head_sha=(\w+)/.exec(joined)?.[1];
      const runs = (w.deep ?? []).map((one, id) => ({ id, ...one }));
      const fits = ({ head_sha, conclusion }: (typeof runs)[number]) =>
        sha === undefined ? conclusion === 'success' : head_sha === sha;
      return { workflow_runs: runs.filter(fits) };
    }
    if (joined.endsWith(`...${BASE}`))
      return { commits: [{ sha: BASE, commit: { message: 'test: it came late\n\nmore' } }] };
    if (joined.startsWith('pr view')) return { headRefOid: w.head ?? HEAD };
    if (graphqlWith(args, 'reviewThreads'))
      return {
        data: {
          repository: {
            pullRequest: {
              reviewThreads: {
                pageInfo: { hasNextPage: false, endCursor: null },
                nodes: (w.threads ?? []).map(({ id, resolved = false }) => ({
                  id,
                  isResolved: resolved,
                  path: 'a.cpp',
                  line: 1,
                  originalLine: 1,
                  opening: { nodes: [{ body: `finding ${id}` }] },
                  latest: { nodes: [{ body: `finding ${id}`, viewerDidAuthor: false }] },
                })),
              },
            },
          },
        },
      };
    if (graphqlWith(args, 'node(id:'))
      return {
        data: {
          node: { comments: { pageInfo: { hasNextPage: false, endCursor: null }, nodes: [] } },
        },
      };
    if (graphqlWith(args, 'mutation')) return { data: { done: {} } };
    // GitHub's REST listings: 100 a page, `page` counted from 1.
    const page = <T>(list: T[]) => {
      const n = Number(/[?&]page=(\d+)/.exec(joined)?.[1] ?? 'missing');
      if (!Number.isInteger(n)) throw new Error(`no page in ${joined}`);
      return list.slice((n - 1) * 100, n * 100);
    };
    if (joined.includes('/pulls/7/reviews?')) return page(w.reviews ?? []);
    if (joined.includes('/check-runs?check_name=developerz.ai%20review&'))
      return { total_count: 1, check_runs: [{ output: { title: w.reviewTitle ?? null } }] };
    if (joined.includes('/actions/runs?head_sha='))
      return { total_count: (w.runs ?? []).length, workflow_runs: page(w.runs ?? []) };
    const jobs = /actions\/runs\/(\d+)\/jobs/.exec(joined)?.[1];
    if (jobs !== undefined) {
      const list = w.jobs?.[jobs] ?? [];
      return { total_count: list.length, jobs: page(list) };
    }
    if (joined.startsWith('run view')) return w.log ?? '';
    if (joined.startsWith('pr merge') || joined.startsWith('run rerun')) return '';
    throw new Error(`unexpected gh ${joined}`);
  };
}

export const called = (calls: string[][], start: string) =>
  calls.filter((args) => args.join(' ').startsWith(start));
