import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from '../lib/git.ts';
import { PUBLISH_JOB, promotionTarget, type Release, stableNewestFirst } from './latest-image.ts';

const out = (tag: string): Release => ({ tag_name: tag, draft: false, prerelease: false });
const draft = (tag: string): Release => ({ ...out(tag), draft: true });
const pre = (tag: string): Release => ({ ...out(tag), prerelease: true });

describe('the releases latest may point at', () => {
  it('are the published stable engine releases, newest version first', () => {
    const releases = [
      out('v1.9.0'),
      out('v1.10.0'),
      draft('v1.11.0'),
      pre('v1.12.0-beta.1'),
      out('v1.12.0-beta.2'),
      out('graph-lite-v3.0.0'),
      out('v2-test'),
    ];
    expect(stableNewestFirst(releases)).toEqual(['v1.10.0', 'v1.9.0']);
  });
});

describe('the release latest moves to', () => {
  const verified = (ok: string[]) => async (tag: string) => ok.includes(tag);

  it('is the newest published stable release whose own release run published it', async () => {
    const releases = [out('v1.0.0'), out('v1.1.0'), draft('v1.2.0')];
    expect(await promotionTarget(releases, verified(['v1.0.0', 'v1.1.0']))).toBe('v1.1.0');
  });

  it('is not the run that asks: a re-run of an old tag still picks the newest', async () => {
    // v1.0.0's re-run took v1.1.0's place in the lock's one pending slot.
    expect(
      await promotionTarget([out('v1.0.0'), out('v1.1.0')], verified(['v1.0.0', 'v1.1.0'])),
    ).toBe('v1.1.0');
  });

  it('skips a release published by hand, with no green publish job of release.yml', async () => {
    expect(await promotionTarget([out('v1.0.0'), out('v1.1.0')], verified(['v1.0.0']))).toBe(
      'v1.0.0',
    );
  });

  it('is none when nothing qualifies', async () => {
    expect(
      await promotionTarget([draft('v1.0.0'), pre('v1.1.0-rc.1')], verified([])),
    ).toBeUndefined();
  });
});

it("names release.yml's publish job as release.yml does", async () => {
  const release = Bun.YAML.parse(
    await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text(),
  ) as { jobs: Record<string, { name?: string }> };
  expect(release.jobs.publish?.name).toBe(PUBLISH_JOB);
});
