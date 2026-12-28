/**
 * Which lanes one CI run needs: the one decision `detect` hands every job of ci.yml. Pure, so
 * it is tested against real past changes without starting a run (ci-plan.test.ts).
 *
 * Four facts decide it, each read from the commit itself:
 *   changed      the files the run's event adds
 *   portable     those of them a macOS or Windows cell can see (portable-change.ts)
 *   releaseOnly  they are only the version bump release-please writes (release-only.ts): its
 *                base built the same code, and release.yml builds and runs the tag
 *   proven       a push to main whose exact tree its pull request's run already judged
 *                (verified-tree.ts): only what a pull request does not run is left
 * Both shortcuts must be established; the default is to run.
 *
 * A PULL REQUEST WAITS, main does not. Its test binaries are split across jobs
 * (suite-shards.ts), and its macOS and Windows cells run the suites that can answer differently
 * there. Main's dev jobs build the whole tree, one per compiler; its portability jobs run
 * the suites the pull request left out.
 */
import {
  computeAffected,
  graphLiteOffLinux,
  macosEngine,
  type PORTABILITY_RUNNERS,
  windowsEngine,
} from './affected.ts';

export type CiEvent = 'pull_request' | 'push' | 'merge_group' | 'workflow_dispatch';

/** How much there is to compile, as the clang-tidy plan finds it (tidy-scope.ts, reachOf). */
export type Reach = 'narrow' | 'wide';

export interface PlanInput {
  event: CiEvent;
  changed: readonly string[];
  portable: readonly string[];
  releaseOnly: boolean;
  proven: boolean;
  reach: Reach;
}

/** One job of the dev suite. */
export interface DevCell {
  compiler: 'clang' | 'gcc';
  shard: string;
}

/** One job on macOS or Windows. */
export interface PortabilityCell {
  runner: (typeof PORTABILITY_RUNNERS)[number];
  /** The engine's suites it runs: those that can answer differently there, all, or none. */
  suite: 'platform' | 'whole' | 'none';
  shard: string;
  /** It also builds graph-lite on its own, with that system's compiler. */
  graph_lite: boolean;
}

/** One job that compiles objects and links nothing (`fill` in ci.yml). */
export interface ObjectsCell {
  /** Whose: a cache of main's, by its name there. */
  cache: 'dev-clang' | 'asan' | 'release';
  shard: string;
}

export interface Plan {
  subsystems: string[];
  /** The dev suite; none when nothing is built. */
  dev: DevCell[];
  /** The ASan suite's shards, `<index>/<total>`; none when nothing is built. */
  asan: string[];
  /** The release build. */
  build: boolean;
  portability: PortabilityCell[];
  /** What clang-tidy looks at, as scripts/tidy.ts takes it; undefined: nothing. */
  tidy: '--changed' | '--all' | undefined;
  /**
   * On main, the caches no other lane of this run fills. On a pull request, half of the release
   * build's objects, when most are to be compiled.
   */
  fill: ObjectsCell[];
  /** Do the jobs of a suite share out what several of them need (shared-objects.ts)? */
  share: boolean;
}

/**
 * How many jobs share the suites. The dev count is for clang on either PR reach: even with a
 * warm cache, testing can be the longest step. Wide PRs also share compilation and split macOS.
 * See docs/standards/dev-loop.md for the timing and runner-time tradeoff.
 */
export const SHARDS = {
  dev: 2,
  asan: 4,
  narrow: { 'macos-15': 1, 'windows-2025': 2 },
  wide: { 'macos-15': 2, 'windows-2025': 2 },
} as const;

const shards = (total: number) => Array.from({ length: total }, (_, i) => `${i + 1}/${total}`);

function portabilityCells(
  portable: readonly string[],
  pull: boolean,
  reach: Reach,
): PortabilityCell[] {
  const graphLite = graphLiteOffLinux(portable);
  const engine = (runner: PortabilityCell['runner']): PortabilityCell[] => {
    const split = shards(pull ? SHARDS[reach][runner] : 1);
    return split.map((shard) => ({
      runner,
      suite: pull ? 'platform' : 'whole',
      shard,
      // The last shard: the first one builds more.
      graph_lite: graphLite && shard === split.at(-1),
    }));
  };
  const cells: PortabilityCell[] = [];
  if (macosEngine(portable)) cells.push(...engine('macos-15'));
  else if (graphLite)
    cells.push({ runner: 'macos-15', suite: 'none', shard: '1/1', graph_lite: true });
  // Main runs it for every build: that is where a break in shared code shows.
  if (!pull || windowsEngine(portable)) cells.push(...engine('windows-2025'));
  return cells;
}

/**
 * The most lanes one run starts: the org runs 20 jobs at once, across every pull request and
 * release. At 19 jobs of 10 minutes another pull request waited for the whole run.
 */
export const MOST_LANES = 18;
/** clang-tidy lints 500 files in eight jobs in the time the ASan shards take. */
const MOST_TIDY = 8;

/** The jobs of a plan beside clang-tidy's. */
export const lanes = ({ dev, asan, build, portability, fill }: Plan): number =>
  dev.length + asan.length + Number(build) + portability.length + fill.length;

/** How many clang-tidy jobs the other lanes of the same run leave room for. */
export function tidyMost(plan: Plan): number {
  const room = MOST_LANES - lanes(plan);
  if (room < Number(plan.tidy !== undefined)) {
    throw new Error(`CI plan has no room for its required lanes within the ${MOST_LANES}-job cap`);
  }
  return Math.min(MOST_TIDY, room);
}

const NOTHING: Omit<Plan, 'subsystems'> = {
  dev: [],
  asan: [],
  build: false,
  portability: [],
  tidy: undefined,
  fill: [],
  share: false,
};

export function planCi(input: PlanInput): Plan {
  const { event, changed, portable, releaseOnly, proven, reach } = input;
  const { subsystems, buildNeeded } = computeAffected([...changed]);
  if (releaseOnly) return { ...NOTHING, subsystems: [] };
  const pull = event === 'pull_request';
  const provenPush = event === 'push' && proven;
  if (!buildNeeded) {
    const tidy = provenPush ? undefined : pull ? '--changed' : '--all';
    return { ...NOTHING, subsystems, tidy };
  }
  const whole = (compiler: DevCell['compiler']): DevCell => ({ compiler, shard: '1/1' });
  const share = pull && reach === 'wide';
  const filled = (...caches: ObjectsCell['cache'][]) =>
    caches.map((cache): ObjectsCell => ({ cache, shard: '1/1' }));
  // Reach changes how the PR compiles, not which clang tests it runs. Other events keep
  // whole compiler cells; a proven push only owes the compiler its PR did not run.
  const dev = pull
    ? shards(SHARDS.dev).map((shard): DevCell => ({ compiler: 'clang', shard }))
    : provenPush
      ? [whole('gcc')]
      : [whole('clang'), whole('gcc')];
  return {
    subsystems,
    dev,
    asan: provenPush ? [] : shards(SHARDS.asan),
    build: !provenPush,
    // A pull request's cell that ran no suite ran whole.
    portability: portabilityCells(portable, pull, reach).filter(
      (cell) => !provenPush || cell.suite !== 'none',
    ),
    // On main every source: what its cache still holds is replayed, so a merge lints what it
    // brought, and the next pull request starts from that.
    tidy: pull ? '--changed' : '--all',
    // No ASan shard compiles the whole tree. Only a push to main saves a cache.
    fill: share
      ? [{ cache: 'release', shard: '2/2' }]
      : event !== 'push'
        ? []
        : provenPush
          ? filled('dev-clang', 'asan', 'release')
          : filled('asan'),
    share,
  };
}
