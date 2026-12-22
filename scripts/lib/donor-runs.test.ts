import { describe, expect, it } from 'bun:test';

import { donorRuns, MAX_DONORS } from './donor-runs.ts';

const run = (id: number, branch: string | null = 'feat/a', repository: number | null = 1) => ({
  id,
  head_sha: `sha${id}`,
  head_branch: branch,
  head_repository: repository === null ? null : { id: repository },
});
const head = { branch: 'feat/a', repository: 1, run: 50, holds: async () => true };
const ask = (runs: ReturnType<typeof run>[]) =>
  donorRuns(async () => ({ workflow_runs: runs }), 'o/r', head);

describe("a pull request's earlier runs", () => {
  it('are named newest first, and only so many', async () => {
    expect(await ask([41, 44, 42, 40, 43, 39].map((id) => run(id)))).toEqual([44, 43, 42, 41]);
    expect(MAX_DONORS).toBe(4);
  });

  it('are neither this run, a newer one, another branch nor a fork with the same branch name', async () => {
    const others = [run(50), run(51), run(43, 'feat/b'), run(42, 'feat/a', 2), run(41, null)];
    expect(await ask([...others, run(40, 'feat/a', null)])).toEqual([]);
  });

  it('are of commits the head still holds: one that was pushed over gives nothing', async () => {
    // Nobody reviews a commit that is no longer in the pull request.
    const runs = [44, 43, 42, 41, 40, 39].map((id) => run(id));
    const holds = async (sha: string) => sha !== 'sha44' && sha !== 'sha42';
    const given = await donorRuns(async () => ({ workflow_runs: runs }), 'o/r', { ...head, holds });
    expect(given).toEqual([43, 41, 40, 39]);
  });

  it('asks for the branch by its encoded name', async () => {
    const asked: string[] = [];
    await donorRuns(
      async (path) => {
        asked.push(path);
        return { workflow_runs: [] };
      },
      'o/r',
      { ...head, branch: 'feat/a&b=c' },
    );
    expect(asked[0]).toEndWith('&branch=feat%2Fa%26b%3Dc');
  });
});
