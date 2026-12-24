import { describe, expect, it } from 'bun:test';

import type { Graph } from './branch-base.ts';
import { donorRuns, MAX_DONORS } from './donor-runs.ts';

const run = (id: number, branch: string | null = 'feat/a', repository: number | null = 1) => ({
  id,
  status: 'completed',
  conclusion: 'success' as string | null,
  head_sha: `sha${id}`,
  head_branch: branch,
  head_repository: repository === null ? null : { id: repository },
});
const head = {
  number: 7,
  branch: 'feat/a',
  repository: 1,
  base: 'main',
  protectedBase: true,
  run: 50,
  holds: async () => true,
};
/** The branch's pull requests: 7 into main, and one more into each of `others`. */
const graphOf =
  (...others: string[]): Graph =>
  async () => {
    const nodes = ['main', ...others].map((baseRefName, i) => ({
      number: 7 + i,
      baseRefName,
      headRepository: { databaseId: 1 },
      timelineItems: { filteredCount: 0 },
    }));
    return { data: { repository: { pullRequests: { totalCount: nodes.length, nodes } } } };
  };
const ask = async (runs: ReturnType<typeof run>[], graph = graphOf()) =>
  (await donorRuns(async () => ({ workflow_runs: runs }), graph, 'o/r', head)).map(({ id }) => id);

describe("a pull request's earlier runs", () => {
  it('are named newest first, and only so many', async () => {
    expect(await ask([41, 44, 42, 40, 43, 39].map((id) => run(id)))).toEqual([44, 43, 42, 41]);
    expect(MAX_DONORS).toBe(4);
  });

  it('say of which commit they are, and which passed', async () => {
    const red = { ...run(44), conclusion: 'failure' };
    const busy = { ...run(43), status: 'in_progress', conclusion: null };
    const answer = async () => ({ workflow_runs: [red, busy, run(42)] });
    expect(await donorRuns(answer, graphOf(), 'o/r', head)).toEqual([
      { id: 44, sha: 'sha44', green: false },
      { id: 43, sha: 'sha43', green: false },
      { id: 42, sha: 'sha42', green: true },
    ]);
  });

  it('are neither this run, a newer one, another branch nor a fork with the same branch name', async () => {
    const others = [run(50), run(51), run(43, 'feat/b'), run(42, 'feat/a', 2), run(41, null)];
    expect(await ask([...others, run(40, 'feat/a', null)])).toEqual([]);
  });

  it('are of commits the head still holds: one that was pushed over gives nothing', async () => {
    // Nobody reviews a commit that is no longer in the pull request.
    const runs = [44, 43, 42, 41, 40, 39].map((id) => run(id));
    const holds = async (sha: string) => sha !== 'sha44' && sha !== 'sha42';
    const answer = async () => ({ workflow_runs: runs });
    const given = await donorRuns(answer, graphOf(), 'o/r', { ...head, holds });
    expect(given.map(({ id }) => id)).toEqual([43, 41, 40, 39]);
  });

  it('are none once the branch also went into another base: whose they are cannot be told', async () => {
    // That pull request's run of the very same commit compiled the other base's code with it.
    expect(await ask([run(44)], graphOf('main'))).toEqual([44]);
    expect(await ask([run(44)], graphOf('anybodys'))).toEqual([]);
  });

  it('are none for a pull request stacked on a branch that a force push can rewrite', async () => {
    // Its runs compiled that base too, and the commits they had of it may be gone from it.
    const stacked = { ...head, protectedBase: false };
    const answer = async () => ({ workflow_runs: [run(44)] });
    expect(await donorRuns(answer, graphOf(), 'o/r', stacked)).toEqual([]);
  });

  it('asks for the branch by its encoded name', async () => {
    const asked: string[] = [];
    await donorRuns(
      async (path) => {
        asked.push(path);
        return { workflow_runs: [] };
      },
      graphOf(),
      'o/r',
      { ...head, branch: 'feat/a&b=c' },
    );
    expect(asked[0]).toEndWith('&branch=feat%2Fa%26b%3Dc');
  });
});
