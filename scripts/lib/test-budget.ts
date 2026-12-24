import { availableParallelism, loadavg } from 'node:os';

import { measured } from './measured.ts';
import type { Ran } from './test-run.ts';

/**
 * The per-test budget: no test in the dev suite may cost more than
 * BUDGET_SECONDS, unless EXEMPT below names it and says why.
 *
 * WHY: a test is never split, so the suite's wall time is bounded below by its
 * slowest one, and one 25 s test idles the other cores for most of it. A budget
 * checked on every run is what stops the next one landing unnoticed: green is
 * green, and nobody reads the timings.
 *
 * Read from the gate's own run (scripts/ctest.ts): the CPU each test burned in
 * it, whichever tests it shared its process with. What a suite sets up is in the
 * first of its tests (tests/support/test_record.cpp).
 *
 * JUDGED ON CPU TIME: a suite run's wall time is the test's own work plus
 * whatever it waited on — cores its siblings held at -j nproc, another
 * checkout's build, a disk journal stalled by a neighbour's fsyncs. The
 * evidence: the eight identical TruncationSweep shards (#157) took 2-10 s when
 * they started first and 0.04-0.3 s after, the same work 100x apart. Nor does
 * wall time bound CPU: a test on four threads for 3 s burns 12 s (#393). So
 * the screen is the CPU each test burned in the suite run, and a test over
 * the budget there is run again by itself and judged by the CPU time it burns
 * alone (user + system, from rusage): what the test COSTS. Wall time stays
 * only as a hang guard, WALL_GUARD_SECONDS, far looser. A test that burns the
 * core fails every time; one that only waited never does.
 */

/**
 * Seconds of wall time one test may take in the dev (Debug, unsanitized)
 * build at `-j nproc`. The slowest unlabelled test measured ~3 s on a 4-core
 * CI runner; the margin absorbs a noisy neighbour, not a slow test.
 */
export const BUDGET_SECONDS = 10;

/** Most runs alone of one CPU overrun; its cheapest decides. */
export const ALONE_RUNS = 3;

/**
 * Tests allowed over the budget, by exact ctest name, each with the reason its
 * cost IS the property under test. Per test, never per suite: a suite-wide
 * exemption would let the next slow test hide beside the first.
 */
export const EXEMPT: Record<string, string> = {
  'engine_daemon_idle_test.DaemonIdleTest.FreshAndAfterEvictionTheDaemonIsOneBlockedThreadWithASmallHeap':
    'measures whether the idle daemon wakes at all, over two real 2.5 s quiet windows',
  'engine_mcp_memory_test.McpMemoryTest.TheSoakOpMixPlateausTheLiveHeapAndWritesNoCheckpointPerEdit':
    'a leak is found by its span: 180 rounds of the whole tool mix put a 16 KiB retained allocation under the 256 B a round it must catch',
};

export interface Overrun {
  name: string;
  /** Its CPU in the suite run. */
  seconds: number;
}

/**
 * Wall seconds a re-run alone may take, whatever its CPU time: a hang guard,
 * not a cost. A test this slow waits on something it should not.
 */
export const WALL_GUARD_SECONDS = 60;

/** One run of a test by itself: wall seconds, and CPU seconds (user + system). */
export interface Measurement {
  wall: number;
  cpu: number;
}

export interface AloneOverrun extends Overrun, Measurement {
  /** Stopped by the wall hang guard: its CPU time is what it used until then. */
  stopped: boolean;
  /** The 1-minute load average as it ran. */
  load: number;
}

/** The hang guard stopped a command: what it had used by then. */
export class WallGuardError extends Error {
  constructor(
    command: string,
    deadlineSeconds: number,
    readonly measured: Measurement,
  ) {
    super(`${command} exceeded the ${deadlineSeconds}s wall deadline`);
    this.name = 'WallGuardError';
  }
}

/** One line for a test over its budget: what it cost, and what the machine was doing. */
export function describeOverrun(
  over: AloneOverrun,
  cores: number = availableParallelism(),
  budget: number = BUDGET_SECONDS,
) {
  const { name, seconds, wall, cpu, stopped, load } = over;
  const busy = load > cores * 1.5 && cpu <= budget;
  return (
    `${name}: ${cpu.toFixed(1)}s CPU, ${wall.toFixed(1)}s wall alone` +
    `${stopped ? ` (stopped by the ${WALL_GUARD_SECONDS}s hang guard)` : ''}, ` +
    `${seconds.toFixed(1)}s in the suite, machine load ${load.toFixed(0)} on ${cores} cores` +
    `${busy ? ': within its CPU budget, so the load is the likely cause' : ''}`
  );
}

/**
 * Every unexempt test over the budget in the suite run AND, run alone by
 * `measure` (up to ALONE_RUNS times, its cheapest run deciding), over it in CPU
 * time or over the wall hang guard. Slowest in the
 * suite first. Only suite overruns are re-run, so `times` must bound each
 * test's CPU from above: the CPU it burned in the suite, never its wall time,
 * which bounds no CPU for a test on several threads.
 */
export async function overBudgetAlone(
  times: Map<string, number>,
  measure: (name: string) => Promise<Measurement>,
  exempt: Record<string, string> = EXEMPT,
  budget: number = BUDGET_SECONDS,
): Promise<AloneOverrun[]> {
  const over: AloneOverrun[] = [];
  // One at a time: two re-runs side by side would be the load again.
  for (const { name, seconds } of overBudget(times, exempt, budget)) {
    let best: Measurement | undefined;
    let stopped = false;
    // A CPU overrun is measured again, up to ALONE_RUNS times, and judged by its cheapest
    // run: another gate on the machine inflates a sample, never every one. A hang is not.
    for (let run = 0; run < ALONE_RUNS && !stopped; ++run) {
      const measured = await measure(name).catch((error: unknown) => {
        if (!(error instanceof WallGuardError)) throw error;
        stopped = true;
        return error.measured;
      });
      if (best === undefined || measured.cpu < best.cpu) best = measured;
      if (stopped || best.cpu <= budget || measured.wall > WALL_GUARD_SECONDS) break;
    }
    const { wall, cpu } = best as Measurement;
    if (stopped || cpu > budget || wall > WALL_GUARD_SECONDS)
      over.push({ name, seconds, wall, cpu, stopped, load: loadavg()[0] ?? 0 });
  }
  return over;
}

/** Run `argv` in `cwd` and measure it; throws a WallGuardError when it had to be stopped. */
export async function measureCommand(
  argv: string[],
  cwd: string,
  deadlineSeconds = WALL_GUARD_SECONDS,
): Promise<Measurement & { code: number; stdout: string }> {
  const { wall, cpu, code, output, stopped } = await measured(
    argv,
    cwd,
    process.env,
    (seconds) => seconds > deadlineSeconds,
    Math.min(1, deadlineSeconds / 4),
  );
  if (cpu === undefined) throw new Error(`no rusage for ${argv[0]}: cannot judge its CPU time`);
  if (stopped) throw new WallGuardError(argv.join(' '), deadlineSeconds, { wall, cpu });
  return { wall, cpu, code, stdout: output };
}

/**
 * Test name → the CPU it burned in the suite, never its wall time, which bounds no CPU: a test
 * may run a pool on every core (issue #393). Throws for a test whose CPU is not known.
 */
export function suiteCpu(ran: readonly Ran[]): Map<string, number> {
  return new Map(
    ran.map(({ test, cpu }) => {
      if (cpu === undefined) throw new Error(`the run says no CPU of '${test.name}'`);
      return [test.name, cpu];
    }),
  );
}

/** Every unexempt test over the budget, slowest first. */
export function overBudget(
  times: Map<string, number>,
  exempt: Record<string, string> = EXEMPT,
  budget: number = BUDGET_SECONDS,
): Overrun[] {
  return [...times]
    .filter(([name, seconds]) => seconds > budget && !(name in exempt))
    .map(([name, seconds]) => ({ name, seconds }))
    .sort((a, b) => b.seconds - a.seconds);
}
