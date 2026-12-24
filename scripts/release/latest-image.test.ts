import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from '../lib/git.ts';
import {
  type Api,
  PUBLISH_JOB,
  placements,
  promotionTarget,
  publishedByRelease,
  type Release,
  releasesOf,
  stableNewestFirst,
} from './latest-image.ts';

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

describe('the names a promotion places', () => {
  const releases = [out('v1.0.0'), out('v1.1.0'), draft('v1.2.0'), out('v0.9.0')];
  const published = async (tag: string) => tag !== 'v0.9.0';
  const place = (own: string | undefined, of = releases) =>
    placements(of, own, published, async (tag) => `commit-of-${tag}`);

  it('are latest and its version on the newest published release', async () => {
    expect(await place('v1.1.0')).toEqual(['v1.1.0 commit-of-v1.1.0 latest']);
    expect(await place(undefined)).toEqual(['v1.1.0 commit-of-v1.1.0 latest']);
  });

  it('are the version of the release that asks too: a newer one may have taken its turn', async () => {
    expect(await place('v1.0.0')).toEqual([
      'v1.0.0 commit-of-v1.0.0',
      'v1.1.0 commit-of-v1.1.0 latest',
    ]);
  });

  it('are none of a draft, or of a release that release.yml did not publish', async () => {
    for (const own of ['v1.2.0', 'v0.9.0', 'main'])
      expect(await place(own)).toEqual(['v1.1.0 commit-of-v1.1.0 latest']);
    expect(await place('v1.2.0', [draft('v1.2.0')])).toEqual([]);
  });
});

it("names release.yml's publish job as release.yml does", async () => {
  const release = Bun.YAML.parse(
    await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text(),
  ) as { jobs: Record<string, { name?: string }> };
  expect(release.jobs.publish?.name).toBe(PUBLISH_JOB);
});

describe("release.yml's verdict on a tag", () => {
  const TAG = 'v1.2.0';
  const run = { id: 5, head_branch: TAG, path: '.github/workflows/release.yml' };
  const job = (name: string, conclusion: string) => ({ name, status: 'completed', conclusion });
  /**
   * GitHub's jobs API answers for the latest attempt unless asked for all, and pages by 100.
   * Attempt 1 published the release; attempt 2, a full re-run, was refused: already published.
   */
  const api: Api = async (path) => {
    if (path.startsWith(`repos/o/r/actions/workflows/release.yml/runs?branch=${TAG}`))
      return { workflow_runs: path.includes('&page=1') ? [run] : [] };
    const jobs = /^repos\/o\/r\/actions\/runs\/5\/jobs\?(.*)$/.exec(path)?.[1];
    if (jobs === undefined) throw new Error(`unexpected request ${path}`);
    const latest = [job(PUBLISH_JOB, 'failure')];
    if (!jobs.includes('filter=all')) return { jobs: jobs.includes('&page=1') ? latest : [] };
    const filler = Array.from({ length: 100 }, (_, i) => job(`build ${i}`, 'success'));
    const pages = [filler, [job(PUBLISH_JOB, 'success'), ...latest]];
    return { jobs: pages[Number(/&page=(\d+)/.exec(jobs)?.[1]) - 1] ?? [] };
  };

  it('is the success of any attempt, on any page: a refused re-run hides none', async () => {
    expect(await publishedByRelease(api, 'o/r', TAG)).toBe(true);
  });

  it('is no success when no attempt published', async () => {
    const failed: Api = async (path) => {
      const answer = (await api(path)) as { jobs?: Array<{ conclusion: string }> };
      if (answer.jobs) for (const j of answer.jobs) j.conclusion = 'failure';
      return answer;
    };
    expect(await publishedByRelease(failed, 'o/r', TAG)).toBe(false);
  });
});

describe('the releases latest chooses from', () => {
  it('are every page of them: a hundred newer graph-lite releases hide no engine one', async () => {
    const graphLite = Array.from({ length: 100 }, (_, i) => out(`graph-lite-v0.${i}.0`));
    const pages = [graphLite, [out('v1.2.0'), out('v1.1.0')]];
    const api: Api = async (path) => {
      const page = Number(/^repos\/o\/r\/releases\?per_page=100&page=(\d+)$/.exec(path)?.[1]);
      if (!page) throw new Error(`unexpected request ${path}`);
      return pages[page - 1] ?? [];
    };
    const releases = await releasesOf(api, 'o/r');
    expect(stableNewestFirst(releases)).toEqual(['v1.2.0', 'v1.1.0']);
  });
});
