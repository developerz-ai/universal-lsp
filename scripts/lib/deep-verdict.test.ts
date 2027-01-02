import { describe, expect, it } from 'bun:test';

import { fakeGh } from './gh-fake.ts';
import { EXIT, merge } from './pr-checks.ts';
import { BASE, called, github, OTHER, REPO, type World } from './pr-world.ts';

describe('bin/pr merge of a release PR of ulsp', () => {
  const branch = 'release-please--branches--main--components--ulsp';
  const deepRun = (head_sha: string, conclusion: string | null = 'success') => ({
    ...{ head_sha, conclusion, status: conclusion === null ? 'in_progress' : 'completed' },
  });
  const same = async (sha: string) => [sha, OTHER]; // OTHER: a release of graph-lite is all between
  const options = { wait: false, timeoutMs: 0, same };
  const merging = async (deep: World['deep'], more = {}) => {
    const fake = fakeGh(github({ branch, ...(deep && { deep }) }));
    const code = await merge(fake.deps, REPO, 7, { ...options, ...more });
    return { code, said: fake.out.join('\n'), merged: called(fake.calls, 'pr merge').length };
  };

  it('merges what the deep checks passed, on its base or on the same code under it', async () => {
    for (const sha of [BASE, OTHER]) {
      const { code, said } = await merging([deepRun(sha), deepRun(BASE, 'failure')]);
      expect(code).toBe(EXIT.ok);
      expect(said).toContain(`the deep checks passed on ${sha.slice(0, 9)}, which is this code`);
    }
  });

  it('says what came to main while they ran, and does not merge: they are void', async () => {
    const { code, said, merged } = await merging([deepRun('d'.repeat(40))]);
    expect({ code, merged }).toEqual({ code: EXIT.refused, merged: 0 });
    expect(said).toBe(
      'NOT MERGING #7: nobody ran the deep checks on ccccccccc, which this release would ship: they ' +
        'were green on ddddddddd, and 1 commit(s) came to main since:\n   ccccccccc test: it came late\n' +
        '   Fix: gh workflow run deep.yml --ref main, an hour, and this command once more',
    );
    expect((await merging(undefined)).said).toContain('ship: they were never green on main. Fix:');
  });

  it('does not merge where they are red, and says how to ask again', async () => {
    const { code, said, merged } = await merging([deepRun(BASE, 'failure')]);
    expect({ code, merged }).toEqual({ code: EXIT.refused, merged: 0 });
    expect(said).toContain('"Deep checks" is failure on ccccccccc, which this release would ship.');
    expect(said).toContain('gh run rerun 0 --failed');
  });

  it('waits for them with --wait, and says that they run without', async () => {
    const now = await merging([deepRun(BASE, null)]);
    expect(now).toMatchObject({ code: EXIT.refused, merged: 0 });
    expect(now.said).toContain('the deep checks still run on ccccccccc');
    let polls = 0;
    const world = () => ({ branch, deep: [deepRun(BASE, polls < 3 ? null : 'success')] });
    const fake = fakeGh((args) => {
      if (args.join(' ').includes('deep.yml')) polls += 1;
      return github(world())(args);
    });
    const waits = { ...options, wait: true, timeoutMs: 3_600_000 };
    expect(await merge(fake.deps, REPO, 7, waits)).toBe(EXIT.ok);
    expect(fake.slept.length).toBeGreaterThan(0);
  });
});

describe('bin/pr merge of a release PR', () => {
  it('merges a release PR as any other, unless its base has gone on without it', async () => {
    const branch = 'release-please--branches--main--components--ulsp';
    const late = fakeGh(github({ branch, behind: 2 }));
    for (const wait of [false, true])
      expect(await merge(late.deps, REPO, 7, { wait, timeoutMs: 60_000 })).toBe(EXIT.refused);
    expect(late.out[0]).toBe(
      'NOT MERGING #7: 2 commit(s) of main are newer than this release PR, and no changelog would have them. Fix: bin/release pr',
    );
    expect(called(late.calls, 'pr merge')).toEqual([]);
    // Any other PR may be behind: what it lacks is in the next changelog.
    const graphLite = branch.replace('ulsp', 'graph-lite'); // its deep checks run at its tag
    for (const { deps } of [fakeGh(github({ branch: graphLite })), fakeGh(github({ behind: 2 }))])
      expect(await merge(deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.ok);
  });
});
