#!/usr/bin/env bun
/**
 * A release ships the exact commit CI already judged: the tagged commit is the
 * squash of a release PR on main, and ci.yml's push run grades it with the
 * required "Aggregate CI" check. Re-running the whole gate on one release runner
 * (ASan included) took longer than the job's timeout and proved nothing new, so
 * release.yml's `verify` job waits for that verdict instead.
 *
 *   bun run scripts/release/ci-passed.ts --sha <commit> [--timeout-min 60]
 *
 * Needs GH_TOKEN with `checks: read` and GITHUB_REPOSITORY.
 */
import { run } from '../lib/cmd.ts';
import { fail, ok } from '../lib/log.ts';

export const REQUIRED_CHECK = 'Aggregate CI';

export type CheckRun = { status: string; conclusion: string | null };
export type Verdict = 'passed' | 'failed' | 'pending';

/**
 * Any successful run passes (a re-run may follow a flake). Otherwise anything
 * still queued or running means wait; only finished, unsuccessful runs fail. No
 * run at all is pending: CI may not have registered it yet.
 */
export function verdict(runs: CheckRun[]): Verdict {
  if (runs.some((r) => r.status === 'completed' && r.conclusion === 'success')) return 'passed';
  if (runs.length === 0 || runs.some((r) => r.status !== 'completed')) return 'pending';
  return 'failed';
}

async function checkRuns(repo: string, sha: string): Promise<CheckRun[]> {
  const name = encodeURIComponent(REQUIRED_CHECK);
  const res = await run([
    'gh',
    'api',
    `repos/${repo}/commits/${sha}/check-runs?check_name=${name}`,
    '--jq',
    '[.check_runs[] | {status, conclusion}]',
  ]);
  if (res.code !== 0) throw new Error(`gh api check-runs for ${sha} failed: ${res.stderr.trim()}`);
  return JSON.parse(res.stdout) as CheckRun[];
}

async function main(argv: string[]): Promise<number> {
  const arg = (flag: string) => {
    const i = argv.indexOf(flag);
    return i >= 0 ? argv[i + 1] : undefined;
  };
  const sha = arg('--sha');
  const repo = process.env.GITHUB_REPOSITORY;
  const timeoutMin = Number(arg('--timeout-min') ?? '60');
  if (!sha || !/^[0-9a-f]{40}$/.test(sha)) {
    fail(`ci-passed: --sha must be a full commit SHA, got "${sha ?? ''}"`);
    return 2;
  }
  if (!repo) {
    fail('ci-passed: GITHUB_REPOSITORY is not set (owner/name)');
    return 2;
  }
  if (!Number.isFinite(timeoutMin) || timeoutMin <= 0) {
    fail(`ci-passed: --timeout-min must be a positive number, got "${arg('--timeout-min')}"`);
    return 2;
  }
  const deadline = Date.now() + timeoutMin * 60_000;
  for (;;) {
    const v = verdict(await checkRuns(repo, sha));
    if (v === 'passed') {
      ok(`ci-passed: "${REQUIRED_CHECK}" succeeded on ${sha}`);
      return 0;
    }
    if (v === 'failed') {
      fail(
        `ci-passed: "${REQUIRED_CHECK}" failed on ${sha}. Fix main, then cut the next release; re-run CI with: gh run rerun <id> --failed`,
      );
      return 1;
    }
    if (Date.now() > deadline) {
      fail(`ci-passed: no "${REQUIRED_CHECK}" verdict on ${sha} after ${timeoutMin} min`);
      return 1;
    }
    await Bun.sleep(30_000);
  }
}

if (import.meta.main) process.exit(await main(process.argv.slice(2)));
