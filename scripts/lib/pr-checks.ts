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
  startedAt?: string;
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
  workflowName?: string;
  startedAt?: string;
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
    ...(item.startedAt ? { startedAt: item.startedAt } : {}),
  };
};

/**
 * A run that the next one of its check cancelled says nothing: an edit of the title or the text
 * starts the title's checks again, and GitHub lists both runs. What failed is never left out.
 */
const superseded = (item: Rollup, all: Rollup[]) =>
  item.conclusion === 'CANCELLED' &&
  all.some(
    (other) =>
      other.name === item.name &&
      other.workflowName === item.workflowName &&
      (other.startedAt ?? '') > (item.startedAt ?? ''),
  );

export async function prState(deps: Deps, repo: Repo, pr: number): Promise<PrState> {
  const fields = 'state,headRefOid,mergeStateStatus,statusCheckRollup';
  const raw = JSON.parse(
    await read(deps, ['pr', 'view', String(pr), '--repo', repo.slug, '--json', fields]),
  ) as { state: string; headRefOid: string; mergeStateStatus: string; statusCheckRollup: Rollup[] };
  const checks = raw.statusCheckRollup ?? [];
  return {
    state: raw.state,
    head: raw.headRefOid,
    mergeState: raw.mergeStateStatus,
    checks: checks.filter((item) => !superseded(item, checks)).map(toCheck),
  };
}

export const notGreen = (checks: Check[]) =>
  checks.filter((check) => !(check.completed && GREEN.has(check.conclusion)));
export const failedChecks = (checks: Check[]) =>
  checks.filter((check) => check.completed && !GREEN.has(check.conclusion));

/** The newest check of that name: a re-run lists it again. */
const named = (checks: Check[], name: string) => checks.findLast((check) => check.name === name);

/** Rollup order breaks ties and is the fallback when reviews cannot be ordered by start time. */
function newestReview(checks: Check[]): Check | undefined {
  const last = named(checks, REVIEW_CHECK);
  if (last?.startedAt === undefined) return last;
  let newest = last;
  let latestStart = last.startedAt;
  for (const check of checks) {
    if (check.name !== REVIEW_CHECK) continue;
    if (check.startedAt === undefined) return last;
    if (check.startedAt >= latestStart) {
      newest = check;
      latestStart = check.startedAt;
    }
  }
  return newest;
}

/** A completed review is a passing verdict only if it succeeded. */
function reviewBlocker(review: Check | undefined): string | undefined {
  if (review?.completed !== true) return `${REVIEW_CHECK} has not completed`;
  if (review.conclusion !== 'SUCCESS')
    return `${REVIEW_CHECK} is ${review.conclusion}, not SUCCESS`;
  return undefined;
}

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

/**
 * Report non-green checks and open threads once CI settles. The named review must
 * succeed on the fresh same-head read after the thread lookup, not just the settled
 * snapshot. Print GitHub's merge state as reported, independently of the exit code.
 */
async function report(deps: Deps, repo: Repo, pr: number, settledOn: PrState): Promise<number> {
  const open = await openThreads(deps, repo, pr);
  const state = await prState(deps, repo, pr);
  // A push since the settled read: those checks are not this head's.
  if (state.head !== settledOn.head) {
    deps.out(`HEAD MOVED: #${pr} is at ${state.head} now, not ${settledOn.head}`);
    return EXIT.headMoved;
  }
  const red = notGreen(state.checks);
  for (const check of red)
    deps.out(`NOT GREEN ${check.name} ${check.status} ${check.conclusion || '-'}`);
  const review = newestReview(state.checks);
  const blocker = reviewBlocker(review);
  if (blocker !== undefined && (review === undefined || !red.includes(review)))
    deps.out(`NOT GREEN ${blocker}`);
  let last = state;
  if (failedChecks(state.checks).length > 0) {
    await ciReport(deps, repo, pr, { sha: state.head, rerun: false });
    // Fetching logs takes a while; a push meanwhile makes all of this the old head's.
    last = await prState(deps, repo, pr);
    if (last.head !== state.head) {
      deps.out(`HEAD MOVED: #${pr} is at ${last.head} now, not ${state.head}`);
      return EXIT.headMoved;
    }
  }
  for (const line of formatThreads(open)) deps.out(line);
  deps.out(`MERGE STATE ${last.mergeState} ${last.head}`);
  return red.length === 0 && blocker === undefined && open.length === 0 ? EXIT.ok : EXIT.refused;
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
  done: (state: PrState, deadline: number) => Promise<number | 'wait'>,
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
    // Before `done`: past the deadline nothing is decided, a merge least of all.
    if (deps.now() >= deadline) {
      deps.out(`TIMED OUT after ${minute} poll(s): #${pr} has not settled`);
      return EXIT.timedOut;
    }
    const verdict = await done(state, deadline);
    if (verdict !== 'wait') return verdict;
    await deps.sleep(Math.max(0, Math.min(POLL_MS, deadline - deps.now())));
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
 * Why a PR with no open thread and no failed check cannot merge yet; undefined when it
 * can. CLEAN alone is not enough: an empty rollup or a review that has not spoken can
 * be CLEAN when those checks are not required.
 */
function notReady(state: PrState): string | undefined {
  if (state.checks.length === 0) return 'no check has reported on this head';
  const aggregate = named(state.checks, AGGREGATE_CHECK);
  if (aggregate === undefined) return `${AGGREGATE_CHECK} has not reported`;
  if (!(aggregate.completed && aggregate.conclusion === 'SUCCESS'))
    return `${AGGREGATE_CHECK} is ${aggregate.completed ? aggregate.conclusion : aggregate.status}, not SUCCESS`;
  const blocker = reviewBlocker(named(state.checks, REVIEW_CHECK));
  if (blocker !== undefined) return blocker;
  const running = state.checks.filter((check) => !check.completed).length;
  if (running > 0) return `${running} check(s) still running`;
  if (state.mergeState !== 'CLEAN') return `merge state is ${state.mergeState}, not CLEAN`;
  return undefined;
}

/**
 * Merge when GitHub says CLEAN, Aggregate CI succeeded, the review completed and no
 * thread is open; otherwise say why. `--wait` polls until then, and stops at a failed
 * check, an open thread or a conflict, none of which waiting fixes.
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
  const decide = async (seen: PrState, deadline: number): Promise<number | 'wait'> => {
    const open = await openThreads(deps, repo, pr);
    if (open.length > 0) {
      for (const line of formatThreads(open)) deps.out(line);
      return refuse(`${open.length} review thread(s) open`);
    }
    // Checks can rerun while the threads are read: judge from a read taken after that.
    // GitHub enforces Aggregate CI and the review at merge time as well (branch rules).
    const state = await prState(deps, repo, pr);
    if (state.head !== seen.head) {
      deps.out(`HEAD MOVED: #${pr} is at ${state.head} now, not ${seen.head}`);
      return EXIT.headMoved;
    }
    const failed = failedChecks(state.checks);
    if (failed.length > 0)
      return refuse(
        `check(s) failed: ${failed.map((c) => `${c.name} ${c.conclusion}`).join(', ')}`,
      );
    if (state.mergeState === 'DIRTY') return refuse('it conflicts with its base (DIRTY)');
    const blocker = notReady(state);
    if (blocker === undefined) {
      // The thread lookup takes time too: past the deadline, nothing merges.
      if (options.wait && deps.now() >= deadline) {
        deps.out(`TIMED OUT: the deadline passed before #${pr} could merge`);
        return EXIT.timedOut;
      }
      return squash(deps, repo, pr, state.head);
    }
    return options.wait ? 'wait' : refuse(blocker);
  };
  if (options.wait) return poll(deps, repo, pr, options, decide);
  const state = await prState(deps, repo, pr);
  if (state.state !== 'OPEN') throw new PrError(`#${pr} is ${state.state}, not open`);
  return decide(state, Number.POSITIVE_INFINITY);
}
