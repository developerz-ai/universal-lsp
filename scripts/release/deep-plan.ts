#!/usr/bin/env bun
/**
 * What deep.yml runs at a commit: a job for each group of scripts/lib/deep.ts, or nothing where a
 * run before this one was green on the same code. That is the usual case at a release: the deep
 * run is of main, and the tag is the release PR's commit on top of it, which writes the version and
 * the changelog. With anything else in between, all of it runs again (sameToDeepChecks). A run that was red, cancelled or is not over proves nothing, and all of it runs.
 *
 *   bun run scripts/release/deep-plan.ts --sha <commit>
 *
 * Prints `jobs=<the matrix>` and `proven=<the commit of the green run, or nothing>`, in Actions
 * into $GITHUB_OUTPUT. Needs GH_TOKEN with `checks: read`, GITHUB_REPOSITORY and the history.
 */
import { appendFileSync } from 'node:fs';

import { cli, usageExit } from '../lib/cli.ts';
import { deepJobs } from '../lib/deep.ts';
import { ok, step } from '../lib/log.ts';
import { type CheckRun, checkRuns, DEEP_CHECK, sameToDeepChecks, verdict } from './ci-passed.ts';

/** The first of `commits` whose deep run was green. */
export async function provenBy(
  commits: readonly string[],
  runsOf: (sha: string) => Promise<CheckRun[]>,
): Promise<string | undefined> {
  for (const sha of commits) if (verdict(await runsOf(sha)) === 'passed') return sha;
  return undefined;
}

if (import.meta.main) {
  const usage = 'bun run scripts/release/deep-plan.ts --sha <commit>';
  const { values } = cli({
    usage,
    about: 'The jobs of the deep run at a commit: none, where the same code has passed it.',
    valued: ['--sha'],
  });
  const sha = values['--sha'] ?? '';
  if (!/^[0-9a-f]{40}$/.test(sha)) usageExit(`--sha '${sha}' is not a full commit SHA`, usage);
  const repo = process.env.GITHUB_REPOSITORY;
  if (!repo) usageExit('GITHUB_REPOSITORY is not set (owner/name)', usage);

  const same = await sameToDeepChecks(sha);
  const proven = await provenBy(same, (commit) => checkRuns(repo, commit, DEEP_CHECK));
  if (proven === undefined)
    step(`no green "${DEEP_CHECK}" on ${same.join(' or ')}: every group runs`);
  else
    ok(`"${DEEP_CHECK}" passed on ${proven}, and ${sha} is the same code: nothing is left to run`);
  const lines = `jobs=${JSON.stringify(deepJobs())}\nproven=${proven ?? ''}\n`;
  if (process.env.GITHUB_OUTPUT) appendFileSync(process.env.GITHUB_OUTPUT, lines);
  else process.stdout.write(lines);
}
