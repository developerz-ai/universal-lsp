import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from '../lib/git.ts';
import { RELEASES, releaseRuns } from './release-runs.ts';

const run = (databaseId: number, headBranch: string, createdAt = `2026-01-${10 + databaseId}`) => ({
  databaseId,
  headBranch,
  headSha: `${databaseId}`.padEnd(40, 'a'),
  createdAt,
});

describe('the earlier releases a trend reads', () => {
  it('takes engine release tags only, not a branch that looks like one or a graph-lite tag', () => {
    const runs = [
      run(1, 'v1.2.0'),
      run(2, 'v2-test'),
      run(3, 'graph-lite-v0.2.0'),
      run(4, 'v1.3.0-rc.1'),
    ];
    expect(releaseRuns(runs).map((r) => r.databaseId)).toEqual([4, 1]);
  });

  it('keeps one run per tag, the newest, so dispatches at one tag cannot tilt the median', () => {
    const runs = [run(1, 'v1.0.0'), run(2, 'v1.0.0'), run(3, 'v1.1.0'), run(4, 'v1.0.0')];
    expect(releaseRuns(runs).map((r) => r.databaseId)).toEqual([4, 3]);
  });

  it(`stops at ${RELEASES} releases, after the duplicates are gone`, () => {
    const tags = Array.from({ length: 20 }, (_, i) => [
      run(2 * i + 1, `v1.${i}.0`),
      run(2 * i + 2, `v1.${i}.0`),
    ]);
    const kept = releaseRuns(
      tags.flat().map((r) => ({
        ...r,
        createdAt: `2026-01-01T00:00:${String(r.databaseId).padStart(2, '0')}Z`,
      })),
    );
    expect(kept).toHaveLength(RELEASES);
    expect(new Set(kept.map((r) => r.headBranch)).size).toBe(RELEASES);
    expect(kept[0]?.headBranch).toBe('v1.19.0');
  });

  it('is what perf.yml reads its history through', async () => {
    const yaml = await Bun.file(`${REPO_ROOT}/.github/workflows/perf.yml`).text();
    expect(yaml).toContain('bun run scripts/perf/release-runs.ts');
    expect(yaml).not.toContain('test("^v[0-9]")');
  });
});
