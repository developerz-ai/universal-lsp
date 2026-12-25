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
 * A PULL REQUEST WAITS, main does not. So a pull request's suites are split when there is much
 * to compile (suite-shards.ts), and its macOS and Windows cells run the suites that can answer
 * differently there. Main runs each whole, in one job: what the pull request left out, and the
 * objects its caches hold.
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

/** The caches a job of `fill` compiles for (ci.yml). */
export type FilledCache = 'dev-clang' | 'asan' | 'release';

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
  /** Main's caches no other lane of this run fills: compile for them, and run nothing. */
  fill: FilledCache[];
}

/**
 * How many jobs share a pull request's suites. `wide` is a push that has most of the engine to
 * compile again: every job it adds compiles part of that twice. A push that compiles little is
 * bound by its tests, and spends no more jobs than keep it under eight. Windows takes 1.7 times
 * Linux's time for the same tests. The counts were re-checked against the full logs of #418
 * (run 51680058999): its widest lanes were two of five ASan shards (12.1 and 10.7 min) and
 * Windows 2/2 (11.5 min), with build 1/2 at 6.9 min after a ccache eviction. Raising the ccache
 * caps in ci.yml removes that compile loss; ASan's suite costs are 2 778 s against dev's 861 s,
 * so four ASan shards and one cell per system cover the suites in ~10 min. A wide PR then has
 * 9 lane jobs plus 9 tidy shards: 18 of the org's 20 slots, leaving two free.
 * docs/standards/dev-loop.md has the arithmetic.
 */
export const SHARDS = {
  narrow: { dev: 1, asan: 4, 'macos-15': 1, 'windows-2025': 1 },
  wide: { dev: 2, asan: 4, 'macos-15': 1, 'windows-2025': 1 },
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

const NOTHING: Omit<Plan, 'subsystems'> = {
  dev: [],
  asan: [],
  build: false,
  portability: [],
  tidy: undefined,
  fill: [],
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
  const whole = (compiler: DevCell['compiler']): DevCell => ({ compiler, shard: '1/1' });
  const dev = pull
    ? shards(SHARDS[reach].dev).map((shard): DevCell => ({ compiler: 'clang', shard }))
    : skip
      ? [whole('gcc')]
      : [whole('clang'), whole('gcc')];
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
    fill: event !== 'push' ? [] : skip ? ['dev-clang', 'asan', 'release'] : ['asan'],
  };
}
