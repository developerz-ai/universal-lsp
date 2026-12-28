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
 * A PULL REQUEST WAITS, so its suites are split (suite-shards.ts), further when there is much to
 * compile, and its macOS and Windows cells run the suites that can answer differently there. Main
 * runs every suite, what the pull request left out, and compiles the objects its caches hold. A
 * release waits for that verdict, so its two longest, gcc's and Windows's, are split as well.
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

/**
 * Which of main's compiler caches a job starts from. A suite main splits leaves one archive for
 * each of its jobs, of what that one compiled: no job has every object. So a job restores its own,
 * which it also saves, and the one `beside` it, or a suite that moved to the other shard, and on a
 * pull request, which splits otherwise, half of what it needs, would be compiled again.
 */
interface Archives {
  cache: string;
  /** '' where main compiles all of it in one job. */
  beside: string;
}

/** One job of the dev suite. */
export interface DevCell extends Archives {
  compiler: 'clang' | 'gcc';
  shard: string;
}

/** One job on macOS or Windows. */
export interface PortabilityCell extends Archives {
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
 * How many jobs share a pull request's suites. `wide` is a push that has most of the engine to
 * compile again: its jobs share that out (`share`). A push that compiles little is bound by its
 * tests, and spends no more jobs than keep it under eight minutes. Windows takes 1.7 times Linux's
 * time for the same tests: in one job it was that push's longest lane, 7.5 and 9.9 minutes, and
 * then the dev suite was. docs/standards/dev-loop.md has the arithmetic.
 *
 * `main` is every other event's, whatever there is to compile. Two at most: a job restores its own
 * archive and one more (Archives).
 */
export const SHARDS = {
  narrow: { dev: 2, asan: 4, 'macos-15': 1, 'windows-2025': 2 },
  wide: { dev: 2, asan: 4, 'macos-15': 2, 'windows-2025': 2 },
  main: { gcc: 2, 'macos-15': 1, 'windows-2025': 2 },
} as const;

const shards = (total: number) => Array.from({ length: total }, (_, i) => `${i + 1}/${total}`);

/** The archives of the job that is `at` among its suite's, of a suite main runs in `total`. */
const archives = (name: string, total: 1 | 2, at: number): Archives => ({
  cache: `${name}-${(at % total) + 1}`,
  beside: total === 1 ? '' : `${name}-${((at + 1) % total) + 1}`,
});

function portabilityCells(
  portable: readonly string[],
  pull: boolean,
  reach: Reach,
): PortabilityCell[] {
  const graphLite = graphLiteOffLinux(portable);
  const engine = (runner: PortabilityCell['runner']): PortabilityCell[] => {
    const split = shards(SHARDS[pull ? reach : 'main'][runner]);
    return split.map((shard, at) => ({
      runner,
      suite: pull ? 'platform' : 'whole',
      shard,
      ...archives('dev-clang', SHARDS.main[runner], at),
      // The last shard: the first one builds more.
      graph_lite: graphLite && shard === split.at(-1),
    }));
  };
  const cells: PortabilityCell[] = [];
  if (macosEngine(portable)) cells.push(...engine('macos-15'));
  else if (graphLite)
    cells.push({
      runner: 'macos-15',
      suite: 'none',
      shard: '1/1',
      ...archives('dev-clang', SHARDS.main['macos-15'], 0),
      graph_lite: true,
    });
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
export const tidyMost = (plan: Plan): number => Math.min(MOST_TIDY, MOST_LANES - lanes(plan));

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
  const skip = event === 'push' && proven;
  if (!buildNeeded) {
    const tidy = skip ? undefined : pull ? '--changed' : '--all';
    return { ...NOTHING, subsystems, tidy };
  }
  // `fill` compiles all of clang's in one job.
  const clang = (shard: string): DevCell => ({
    compiler: 'clang',
    shard,
    cache: 'dev-clang',
    beside: '',
  });
  const gcc = shards(SHARDS.main.gcc).map(
    (shard, at): DevCell => ({
      compiler: 'gcc',
      shard,
      ...archives('dev-gcc', SHARDS.main.gcc, at),
    }),
  );
  const share = pull && reach === 'wide';
  const filled = (...caches: ObjectsCell['cache'][]) =>
    caches.map((cache): ObjectsCell => ({ cache, shard: '1/1' }));
  const dev = pull ? shards(SHARDS[reach].dev).map(clang) : skip ? gcc : [clang('1/1'), ...gcc];
  return {
    subsystems,
    dev,
    asan: skip ? [] : shards(SHARDS[reach].asan),
    build: !skip,
    // A pull request's cell that ran no suite ran whole.
    portability: portabilityCells(portable, pull, reach).filter(
      (cell) => !skip || cell.suite !== 'none',
    ),
    // On main every source: what its cache still holds is replayed, so a merge lints what it
    // brought, and the next pull request starts from that.
    tidy: pull ? '--changed' : '--all',
    // No ASan shard compiles the whole tree. Only a push to main saves a cache.
    fill: share
      ? [{ cache: 'release', shard: '2/2' }]
      : event !== 'push'
        ? []
        : skip
          ? filled('dev-clang', 'asan', 'release')
          : filled('asan'),
    share,
  };
}
