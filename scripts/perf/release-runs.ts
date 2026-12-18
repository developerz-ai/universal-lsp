#!/usr/bin/env bun
/**
 * The earlier releases the trend reads (perf.yml): from `gh run list --json
 * databaseId,createdAt,headSha,headBranch` on stdin, one line per release,
 * `<run id> <ISO date>_<sha>`, newest first.
 *
 * A sample is an engine release only when its ref is an engine release tag: a run by hand on a
 * branch named like one (`v2-test`) or at a graph-lite tag is not. Each tag counts once, its
 * newest successful run, so dispatching one tag again cannot tilt the median.
 *
 *   gh run list ... --json databaseId,createdAt,headSha,headBranch | bun run scripts/perf/release-runs.ts
 */
import { cli } from '../lib/cli.ts';

/** How many releases the trend reads. */
export const RELEASES = 14;
/** An engine release tag: `v` and a semantic version, a prerelease included. */
const ENGINE_TAG = /^v\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?$/;

export interface Run {
  databaseId: number;
  createdAt: string;
  headSha: string;
  headBranch: string;
}

export function releaseRuns(runs: readonly Run[]): Run[] {
  const newest = new Map<string, Run>();
  for (const run of runs) {
    if (!ENGINE_TAG.test(run.headBranch)) continue;
    const kept = newest.get(run.headBranch);
    if (kept === undefined || run.createdAt > kept.createdAt) newest.set(run.headBranch, run);
  }
  return [...newest.values()]
    .sort((a, b) => b.createdAt.localeCompare(a.createdAt))
    .slice(0, RELEASES);
}

if (import.meta.main) {
  cli({
    usage:
      'gh run list ... --json databaseId,createdAt,headSha,headBranch | bun run scripts/perf/release-runs.ts',
    about: 'The earlier engine releases the perf trend reads, one run per tag.',
  });
  const runs = JSON.parse(await Bun.stdin.text()) as Run[];
  for (const run of releaseRuns(runs))
    console.log(`${run.databaseId} ${run.createdAt}_${run.headSha.slice(0, 9)}`);
}
