#!/usr/bin/env bun
/**
 * Where the image channel `latest` may point: the newest engine release that release.yml
 * verified and published. Not CI's verdict on the tag: a release whose Rust ground truth or
 * any other verification failed stays a draft, and its image must not become the channel.
 *
 *   bun run scripts/release/latest-image.ts
 *       prints the newest published stable release whose release.yml publish job succeeded
 *
 * Never "the tag that asks". scripts/release/promote-latest.sh runs this at both ends of a
 * release, under one lock: images.yml once the image is pushed, release.yml once the release
 * is published. Whichever finishes last finds both done and promotes; a re-run of an old tag
 * that takes a newer one's place in the lock's pending slot promotes the newer one.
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

async function api<T>(path: string): Promise<T> {
  const res = await run(['gh', 'api', path]);
  if (res.code !== 0) throw new Error(`gh api ${path}: ${res.stderr.trim()}`);
  return JSON.parse(res.stdout) as T;
}

const releasesOf = (repo: string) => api<Release[]>(`repos/${repo}/releases?per_page=100`);

/** The publish jobs of release.yml's runs at exactly `tag`. */
async function publishJobs(repo: string, tag: string): Promise<Job[]> {
  const { workflow_runs: runs } = await api<{
    workflow_runs: Array<{ id: number; head_branch: string | null; path: string }>;
  }>(
    `repos/${repo}/actions/workflows/release.yml/runs?branch=${encodeURIComponent(tag)}&per_page=20`,
  );
  const jobs: Job[] = [];
  for (const r of runs.filter(
    (r) => r.head_branch === tag && r.path === '.github/workflows/release.yml',
  )) {
    const { jobs: all } = await api<{ jobs: Array<Job & { name: string }> }>(
      `repos/${repo}/actions/runs/${r.id}/jobs?per_page=100`,
    );
    for (const { name, status, conclusion } of all)
      if (name === PUBLISH_JOB) jobs.push({ status, conclusion });
  }
  return jobs;
}

if (import.meta.main) {
  const USAGE = 'bun run scripts/release/latest-image.ts';
  cli({ usage: USAGE, about: 'Which release the image channel `latest` may point at.' });
  const repo = process.env.GITHUB_REPOSITORY;
  if (!repo) usageExit('GITHUB_REPOSITORY is not set (owner/name)', USAGE);
  const tag = await promotionTarget(await releasesOf(repo), async (tag) =>
    (await publishJobs(repo, tag)).some(
      (j) => j.status === 'completed' && j.conclusion === 'success',
    ),
  );
  if (tag !== undefined) console.log(tag);
}
