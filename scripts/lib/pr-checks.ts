/**
 * A pull request's head, checks and merge state, and the two loops that wait on them:
 * `wait` (until CI and the review have spoken) and `merge` (until GitHub says CLEAN).
 */
import { type Deps, PrError, type Repo, read } from './gh.ts';
import { ciReport } from './pr-ci.ts';
import { formatThreads, openThreads } from './pr-threads.ts';

/** bin/pr's exit codes; `bin/pr --help` prints them. */
export const EXIT = { ok: 0, failed: 1, usage: 2, refused: 3, headMoved: 4, timedOut: 5 } as const;

export const REVIEW_CHECK = 'developerz.ai review';
export const AGGREGATE_CHECK = 'Aggregate CI';
export const POLL_MS = 60_000;
const GREEN = new Set(['SUCCESS', 'SKIPPED', 'NEUTRAL']);

export interface Check {
  name: string;
  status: string;
  completed: boolean;
  conclusion: string;
}

export interface PrState {
  state: string;
  head: string;
  mergeState: string;
  checks: Check[];
}

/** A check run or a commit status, as `gh pr view --json statusCheckRollup` gives either. */
interface Rollup {
  __typename?: string;
  name?: string;
  context?: string;
  status?: string;
  conclusion?: string | null;
  state?: string;
}

const toCheck = (item: Rollup): Check => {
  if (item.__typename === 'StatusContext') {
    const state = item.state ?? 'PENDING';
    const completed = state !== 'PENDING' && state !== 'EXPECTED';
    return { name: item.context ?? '?', status: state, completed, conclusion: state };
  }
  const status = item.status ?? 'COMPLETED';
  return {
    name: item.name ?? '?',
    status,
    completed: status === 'COMPLETED',
    conclusion: item.conclusion ?? '',
  };
};

export async function prState(deps: Deps, repo: Repo, pr: number): Promise<PrState> {
  const fields = 'state,headRefOid,mergeStateStatus,statusCheckRollup';
  const raw = JSON.parse(
    await read(deps, ['pr', 'view', String(pr), '--repo', repo.slug, '--json', fields]),
  ) as { state: string; headRefOid: string; mergeStateStatus: string; statusCheckRollup: Rollup[] };
  return {
    state: raw.state,
    head: raw.headRefOid,
    mergeState: raw.mergeStateStatus,
    checks: (raw.statusCheckRollup ?? []).map(toCheck),
  };
}

export const notGreen = (checks: Check[]) =>
  checks.filter((check) => !(check.completed && GREEN.has(check.conclusion)));
export const failedChecks = (checks: Check[]) =>
  checks.filter((check) => check.completed && !GREEN.has(check.conclusion));

/** The newest check of that name: a re-run lists it again. */
const named = (checks: Check[], name: string) => checks.findLast((check) => check.name === name);

/** Every check ended and the review spoke, or the aggregate already failed. */
export function settled(checks: Check[]): boolean {
  const aggregate = named(checks, AGGREGATE_CHECK);
  if (aggregate?.completed && aggregate.conclusion === 'FAILURE') return true;
  return (
    checks.every((check) => check.completed) && named(checks, REVIEW_CHECK)?.completed === true
  );
}

/** `4h`, `30m`, `90s` → milliseconds; undefined when it is none of those. */
export function parseDuration(text: string): number | undefined {
  const [, count, unit] = /^([1-9]\d*)([smh])$/.exec(text) ?? [];
  if (count === undefined || unit === undefined) return undefined;
  return Number(count) * { s: 1_000, m: 60_000, h: 3_600_000 }[unit as 's' | 'm' | 'h'];
}

export interface Poll {
  /** The head this run is about; a push moves it and ends the wait. */
  sha?: string;
  timeoutMs: number;
}

/** What was not green, the open threads, the merge state, after CI settled. */
async function report(deps: Deps, repo: Repo, pr: number, state: PrState): Promise<number> {
  const red = notGreen(state.checks);
  for (const check of red)
    deps.out(`NOT GREEN ${check.name} ${check.status} ${check.conclusion || '-'}`);
  if (failedChecks(state.checks).length > 0)
    await ciReport(deps, repo, pr, { sha: state.head, rerun: false });
  const open = await openThreads(deps, repo, pr);
  for (const line of formatThreads(open)) deps.out(line);
  const fresh = await prState(deps, repo, pr);
  deps.out(`MERGE STATE ${fresh.mergeState} ${fresh.head}`);
  return red.length === 0 && open.length === 0 ? EXIT.ok : EXIT.refused;
}

/**
 * Poll until `done` says so. A moved head, a closed PR and the deadline end the wait
 * with their exit code; `done` returning a number ends it with that one.
 */
async function poll(
  deps: Deps,
  repo: Repo,
  pr: number,
  options: Poll,
  done: (state: PrState) => Promise<number | 'wait'>,
): Promise<number> {
  const deadline = deps.now() + options.timeoutMs;
  let sha = options.sha;
  for (let minute = 0; ; minute++) {
    const state = await prState(deps, repo, pr);
    sha ??= state.head;
    if (state.head !== sha) {
      deps.out(`HEAD MOVED: #${pr} is at ${state.head} now, not ${sha}`);
      return EXIT.headMoved;
    }
    if (state.state !== 'OPEN') {
      deps.out(`#${pr} is ${state.state}`);
      return EXIT.refused;
    }
    const verdict = await done(state);
    if (verdict !== 'wait') return verdict;
    if (deps.now() >= deadline) {
      deps.out(`TIMED OUT after ${minute} min: #${pr} has not settled`);
      return EXIT.timedOut;
    }
    await deps.sleep(POLL_MS);
  }
}

export const wait = (deps: Deps, repo: Repo, pr: number, options: Poll) =>
  poll(deps, repo, pr, options, async (state) =>
    settled(state.checks) ? report(deps, repo, pr, state) : 'wait',
  );

/** Squash-merge at exactly the head the checks ran on. */
async function squash(deps: Deps, repo: Repo, pr: number, head: string): Promise<number> {
  const args = ['pr', 'merge', String(pr), '--repo', repo.slug, '--squash'];
  const said = await read(deps, [...args, '--match-head-commit', head]);
  if (said.trim() !== '') deps.out(said.trim());
  deps.out(`MERGED #${pr} at ${head}`);
  return EXIT.ok;
}

/**
 * Merge when GitHub says CLEAN and no thread is open; otherwise say why. `--wait` polls
 * until then, and stops at a failed check, an open thread or a conflict, none of which
 * waiting fixes.
 */
export async function merge(
  deps: Deps,
  repo: Repo,
  pr: number,
  options: Poll & { wait: boolean },
): Promise<number> {
  const refuse = (why: string) => {
    deps.out(`NOT MERGING #${pr}: ${why}`);
    return EXIT.refused;
  };
  const decide = async (state: PrState): Promise<number | 'wait'> => {
    const open = await openThreads(deps, repo, pr);
    if (open.length > 0) {
      for (const line of formatThreads(open)) deps.out(line);
      return refuse(`${open.length} review thread(s) open`);
    }
    const ready = state.mergeState === 'CLEAN' && (!options.wait || settled(state.checks));
    if (ready) return squash(deps, repo, pr, state.head);
    if (!options.wait) return refuse(`merge state is ${state.mergeState}, not CLEAN`);
    const failed = failedChecks(state.checks);
    if (failed.length > 0)
      return refuse(
        `check(s) failed: ${failed.map((c) => `${c.name} ${c.conclusion}`).join(', ')}`,
      );
    if (state.mergeState === 'DIRTY') return refuse('it conflicts with its base (DIRTY)');
    return 'wait';
  };
  if (options.wait) return poll(deps, repo, pr, options, decide);
  const state = await prState(deps, repo, pr);
  if (state.state !== 'OPEN') throw new PrError(`#${pr} is ${state.state}, not open`);
  return decide(state);
}
