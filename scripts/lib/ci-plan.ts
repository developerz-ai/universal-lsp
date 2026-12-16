/**
 * Which lanes one CI run needs: the one decision `detect` hands every job of ci.yml. Pure, so
 * it is tested against real past changes without starting a run (ci-plan.test.ts).
 *
 * Three facts decide it, each read from the commit itself:
 *   changed      the files the run's event adds
 *   releaseOnly  they are only the version bump release-please writes (release-only.ts): its
 *                base built the same code, and release.yml builds and runs the tag
 *   proven       a push to main whose exact tree its pull request's run already judged
 *                (verified-tree.ts): only what a pull request does not run is left
 * Both shortcuts must be established; the default is to run.
 */
import { computeAffected, macosEngine, portabilityRunners } from './affected.ts';

export type CiEvent = 'pull_request' | 'push' | 'merge_group' | 'workflow_dispatch';

export interface PlanInput {
  event: CiEvent;
  changed: readonly string[];
  releaseOnly: boolean;
  proven: boolean;
}

export interface Plan {
  subsystems: string[];
  /** The dev suite's compilers; none when nothing is built. */
  compilers: Array<'clang' | 'gcc'>;
  /** The ASan suite and the release build: what every build runs but a proven push. */
  build: boolean;
  /** The macOS and Windows cells. */
  portability: string[];
  /** The macOS cell runs the engine's suite, not graph-lite's standalone build alone. */
  macosEngine: boolean;
  /** What clang-tidy looks at, as scripts/tidy.ts takes it; undefined: nothing. */
  tidy: '--changed' | '--all' | undefined;
  /** Compile for main's caches, and run nothing: no other lane of this run would. */
  fill: boolean;
}

export function planCi({ event, changed, releaseOnly, proven }: PlanInput): Plan {
  if (releaseOnly)
    return {
      subsystems: [],
      compilers: [],
      build: false,
      portability: [],
      macosEngine: false,
      tidy: undefined,
      fill: false,
    };
  const { subsystems, buildNeeded } = computeAffected([...changed]);
  const pull = event === 'pull_request';
  const skip = event === 'push' && proven;
  const cells = portabilityRunners(subsystems, changed, pull);
  // The pull request ran its own cells and its own compiler on this tree.
  const ran = skip ? portabilityRunners(subsystems, changed, true) : [];
  const portability = cells.filter((cell) => !ran.includes(cell));
  return {
    subsystems,
    compilers: !buildNeeded ? [] : pull ? ['clang'] : skip ? ['gcc'] : ['clang', 'gcc'],
    build: buildNeeded && !skip,
    portability,
    macosEngine: portability.includes('macos-15') && macosEngine(changed),
    tidy: skip ? undefined : pull ? '--changed' : '--all',
    fill: skip && buildNeeded,
  };
}
