#!/usr/bin/env bun
/**
 * A release ships code CI already judged: the required "Aggregate CI" check of main's push
 * run. Re-running the whole gate on one release runner (ASan included) took longer than the
 * job's timeout and proved nothing new, so release.yml's `verify` job waits for that verdict.
 *
 * The tagged commit is a version bump, and ci.yml runs only the guards on one: its own green
 * says nothing about the code under it. So every commit must have passed from the tag down to
 * the first that CI built and tested. Without that a red main could be released by merging
 * the release PR on top of it.
 *
 *   bun run scripts/release/ci-passed.ts --sha <commit> [--check <name>] [--timeout-min 60]
 *
 * --check waits for another check, on that commit alone: what release-please.yml started at the
 * tag and the release must not ship without (RUST_TRUTH_CHECK, DEEP_CHECK).
 *
 * Needs GH_TOKEN with `checks: read`, GITHUB_REPOSITORY and the commits' history.
 */
import { computeAffected } from '../lib/affected.ts';
import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok, warn } from '../lib/log.ts';
import { releaseOnly } from '../lib/release-only.ts';

export const REQUIRED_CHECK = 'Aggregate CI';
/** The job of rust-truth.yml: its own run, because it executes code no release job may share. */
export const RUST_TRUTH_CHECK = 'SCIP ground truth (Rust)';
/** The last job of deep.yml: every group of the deep run is green, here or on the same code before. */
export const DEEP_CHECK = 'Deep checks';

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

/** More commits than this in a row that build nothing is a history somebody should look at. */
const MAX_UNBUILT = 50;

/** `sha` and the commits under it, down to the first of which `differs` says yes. */
async function downFrom(
  sha: string,
  root: string,
  differs: (changed: string[], parent: string, at: string) => Promise<boolean>,
): Promise<string[]> {
  const git = async (...argv: string[]) => {
    const done = await run(['git', ...argv], root);
    if (done.code !== 0)
      throw new Error(`git ${argv.join(' ')}: ${done.stderr.trim()}. Fix: fetch the full history`);
    return done.stdout;
  };
  const commits = [sha];
  for (let at = sha; commits.length <= MAX_UNBUILT; ) {
    const parent = (await git('rev-parse', '--verify', `${at}^`)).trim();
    const changed = (await git('diff', '-z', '--no-renames', '--name-only', parent, at))
      .split('\0')
      .filter(Boolean);
    if (await differs(changed, parent, at)) return commits;
    commits.push(parent);
    at = parent;
  }
  throw new Error(`none of the ${MAX_UNBUILT} commits up to ${sha} builds anything`);
}

/**
 * `sha` and the commits under it, down to the first whose push run built and tested the code:
 * the ones whose verdicts together say that the code at `sha` passed.
 */
export const commitsToJudge = (sha: string, root = REPO_ROOT): Promise<string[]> =>
  downFrom(
    sha,
    root,
    async (changed, parent, at) =>
      computeAffected(changed).buildNeeded && !(await releaseOnly(parent, at, root)),
  );

/**
 * `sha` and the commits under it that the deep checks cannot tell from it: between them there is what
 * release-please writes for a release and nothing else, read from the content and never from the
 * author or the title. A tag is always such a commit, one on top of the code that was checked. Its
 * changelog is the one text the soak indexes that no deep run has read: asking for it would cost every
 * release that hour. No other change is let through, a page of docs included: what the deep checks read
 * is asked nowhere else.
 */
export const sameToDeepChecks = (sha: string, root = REPO_ROOT): Promise<string[]> =>
  downFrom(sha, root, async (_, parent, at) => !(await releaseOnly(parent, at, root)));

/** Failed calls in a row after which it is no hiccup of the API. */
const ATTEMPTS = 5;

/**
 * The runs of `check` on `sha`. A release waits here for hours, a call every half minute, and one of
 * them that GitHub answers with a 502 is no verdict: it is asked again, `pause` ms later.
 */
export async function checkRuns(
  repo: string,
  sha: string,
  check: string,
  pause = 10_000,
): Promise<CheckRun[]> {
  const name = encodeURIComponent(check);
  const path = `repos/${repo}/commits/${sha}/check-runs?check_name=${name}`;
  for (let attempt = 1; ; attempt++) {
    const res = await run(['gh', 'api', path, '--jq', '[.check_runs[] | {status, conclusion}]']);
    if (res.code === 0) return JSON.parse(res.stdout) as CheckRun[];
    const why = `gh api check-runs for ${sha} failed: ${res.stderr.trim()}`;
    if (attempt === ATTEMPTS) throw new Error(`${why}, ${ATTEMPTS} times in a row`);
    warn(`ci-passed: ${why}. Asking again`);
    await Bun.sleep(pause);
  }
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
  const check = arg('--check');
  if (argv.includes('--check') && !check) {
    fail('ci-passed: --check needs the name of a check');
    return 2;
  }
  const deadline = Date.now() + timeoutMin * 60_000;
  for (const commit of check === undefined ? await commitsToJudge(sha) : [sha]) {
    const code = await judge(repo, commit, check ?? REQUIRED_CHECK, deadline, timeoutMin);
    if (code !== 0) return code;
  }
  return 0;
}

/**
 * Says why the release stops here, in Actions on the run's own page: the builds beside this job may
 * be green, and all that would have followed is only `skipped`.
 */
function refuse(why: string): void {
  fail(`ci-passed: ${why}`);
  if (process.env.GITHUB_ACTIONS)
    console.log(`::error title=Nothing is released::${why}`.replaceAll('\n', ' '));
}

/** Wait for the verdict on one commit: 0 when it passed, 1 when it failed or never came. */
async function judge(
  repo: string,
  sha: string,
  check: string,
  deadline: number,
  timeoutMin: number,
): Promise<number> {
  for (;;) {
    const v = verdict(await checkRuns(repo, sha, check));
    if (v === 'passed') {
      ok(`ci-passed: "${check}" succeeded on ${sha}`);
      return 0;
    }
    if (v === 'failed') {
      refuse(
        `"${check}" failed on ${sha}. A flake: re-run that run, and once it is green and this one is ` +
          `over, gh run rerun ${process.env.GITHUB_RUN_ID ?? '<this run>'} --failed goes on from here. ` +
          'A defect: delete the draft release, fix main, and merge the next release PR.',
      );
      return 1;
    }
    if (Date.now() > deadline) {
      refuse(
        `no "${check}" verdict on ${sha} after ${timeoutMin} min. Start or finish that run, then: ` +
          `gh run rerun ${process.env.GITHUB_RUN_ID ?? '<this run>'} --failed`,
      );
      return 1;
    }
    await Bun.sleep(30_000);
  }
}

if (import.meta.main) process.exit(await main(process.argv.slice(2)));
