#!/usr/bin/env bun
/**
 * Which release an image may be named after, and where the channel `latest` may point: the
 * engine releases that release.yml verified and published, and the newest of them. Not CI's
 * verdict on the tag: a release whose Rust ground truth or any other verification failed stays
 * a draft, and its image must carry neither its version nor the channel.
 *
 *   bun run scripts/release/latest-image.ts
 *       prints `<tag> <commit> latest` of the newest published stable release whose release.yml
 *       publish job succeeded, after `<tag> <commit>` of $GITHUB_REF_NAME if that is an older one
 *
 * `latest` is never "the tag that asks". scripts/release/promote-latest.sh runs this at both
 * ends of a release, under one lock: images.yml once the image is pushed, release.yml once the
 * release is published. Whichever finishes last finds both done and promotes; a run of an old
 * tag that takes a newer one's place in the lock's pending slot promotes the newer one.
 *
 * Needs GH_TOKEN with `contents: read` and `actions: read`, and GITHUB_REPOSITORY.
 */
import { cli, usageExit } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';

/** release.yml's job that publishes the draft, the last thing its verification allows. */
export const PUBLISH_JOB = 'Publish the release';

/** A job of a workflow run, as far as a verdict needs. */
interface Job {
  status: string;
  conclusion: string | null;
}

const STABLE = /^v(\d+)\.(\d+)\.(\d+)$/;

/** A GitHub release as the REST API lists it. */
export interface Release {
  tag_name: string;
  draft: boolean;
  prerelease: boolean;
}

const version = (tag: string) => (STABLE.exec(tag) ?? []).slice(1).map(Number);

/** The published stable engine releases, newest version first. */
export function stableNewestFirst(releases: Release[]): string[] {
  return releases
    .filter((r) => !r.draft && !r.prerelease && STABLE.test(r.tag_name))
    .map((r) => r.tag_name)
    .sort((a, b) => {
      const [x, y] = [version(a), version(b)];
      for (let i = 0; i < 3; i++) if (x[i] !== y[i]) return (y[i] ?? 0) - (x[i] ?? 0);
      return 0;
    });
}

/** The newest published stable release that release.yml itself published. */
export async function promotionTarget(
  releases: Release[],
  published: (tag: string) => Promise<boolean>,
): Promise<string | undefined> {
  for (const tag of stableNewestFirst(releases)) if (await published(tag)) return tag;
  return undefined;
}

/**
 * The lines promote-latest.sh places tags by, `own` the tag of the run that asks. Its own release
 * is one of them although a newer one is out: that one's run may have promoted before this image
 * was there.
 */
export async function placements(
  releases: Release[],
  own: string | undefined,
  published: (tag: string) => Promise<boolean>,
  commitOf: (tag: string) => Promise<string>,
): Promise<string[]> {
  const newest = await promotionTarget(releases, published);
  if (newest === undefined) return [];
  const older = stableNewestFirst(releases).filter((tag) => tag === own && tag !== newest);
  const lines: string[] = [];
  for (const tag of older) if (await published(tag)) lines.push(`${tag} ${await commitOf(tag)}`);
  return [...lines, `${newest} ${await commitOf(newest)} latest`];
}

/** A GET of one GitHub REST path; throws when it does not answer. */
export type Api = (path: string) => Promise<unknown>;

const PAGE = 100;

/**
 * Every item of a paginated list, the answer itself or its `key`: pages are read to the first
 * short one.
 */
async function all<T>(api: Api, path: string, key?: string): Promise<T[]> {
  const items: T[] = [];
  const query = path.includes('?') ? '&' : '?';
  for (let page = 1; ; page++) {
    const answer = await api(`${path}${query}per_page=${PAGE}&page=${page}`);
    const got = (key === undefined ? answer : (answer as Record<string, T[]>)[key]) as T[];
    if (!Array.isArray(got))
      throw new Error(`${path}: expected a list${key === undefined ? '' : ` under '${key}'`}`);
    items.push(...got);
    if (got.length < PAGE) return items;
  }
}

/** Every release, all pages: engine and graph-lite releases share one list. */
export const releasesOf = (api: Api, repo: string): Promise<Release[]> =>
  all<Release>(api, `repos/${repo}/releases`);

/**
 * Did release.yml publish `tag`: did its publish job succeed in ANY attempt of any of its runs
 * at exactly that tag? The jobs API answers for the latest attempt unless asked for all, and a
 * full re-run of a published release fails its publish job (it built other bytes than the
 * public ones, and refuses to replace them): asking the latest alone would forget the success and move `latest` back a release.
 */
export async function publishedByRelease(api: Api, repo: string, tag: string): Promise<boolean> {
  const runs = await all<{ id: number; head_branch: string | null; path: string }>(
    api,
    `repos/${repo}/actions/workflows/release.yml/runs?branch=${encodeURIComponent(tag)}`,
    'workflow_runs',
  );
  for (const r of runs) {
    if (r.head_branch !== tag || r.path !== '.github/workflows/release.yml') continue;
    const jobs = await all<Job & { name: string }>(
      api,
      `repos/${repo}/actions/runs/${r.id}/jobs?filter=all`,
      'jobs',
    );
    if (
      jobs.some(
        (j) => j.name === PUBLISH_JOB && j.status === 'completed' && j.conclusion === 'success',
      )
    )
      return true;
  }
  return false;
}

/** GitHub's REST API, through the `gh` the runner has. */
async function gh(path: string): Promise<unknown> {
  const res = await run(['gh', 'api', path]);
  if (res.code !== 0) throw new Error(`gh api ${path}: ${res.stderr.trim()}`);
  return JSON.parse(res.stdout);
}

if (import.meta.main) {
  const USAGE = 'bun run scripts/release/latest-image.ts';
  cli({ usage: USAGE, about: 'Which releases an image may be named after, `latest` included.' });
  const repo = process.env.GITHUB_REPOSITORY;
  if (!repo) usageExit('GITHUB_REPOSITORY is not set (owner/name)', USAGE);
  const lines = await placements(
    await releasesOf(gh, repo),
    process.env.GITHUB_REF_NAME,
    (tag) => publishedByRelease(gh, repo, tag),
    async (tag) => ((await gh(`repos/${repo}/commits/${tag}`)) as { sha: string }).sha,
  );
  for (const line of lines) console.log(line);
}
