import { open } from 'node:fs/promises';
import { availableParallelism, loadavg } from 'node:os';
import { join } from 'node:path';
import { track } from './cmd.ts';
import { scratchDir } from './scratch.ts';

/**
 * The per-test wall-time budget: no test in the dev suite may take longer than
 * BUDGET_SECONDS, unless EXEMPT below names it and says why.
 *
 * WHY: ctest runs one process per test across every core, so the suite's wall
 * time is bounded below by its slowest test, and one 25 s test idles the other
 * cores for most of it. A budget checked on every run is what stops the next
 * one landing unnoticed: green is green, and nobody reads the timings.
 *
 * Read from the gate's own ctest run (scripts/ctest.ts): its tests, their
 * wall times, and the CPU each burned in it (ctest-cpu.ts).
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

export interface TestCommand {
  argv: string[];
  cwd: string;
  /** PASS_REGULAR_EXPRESSION: its output must match one, whatever its exit. */
  passes: RegExp[];
}

/** Whether ctest would call this run of `command` passed. */
export function passed(command: TestCommand, code: number, output: string): boolean {
  if (command.passes.length === 0) return code === 0;
  return command.passes.some((expression) => expression.test(output));
}

/**
 * The command and directory ctest has REGISTERED for `name`, from the output
 * of `ctest --show-only=json-v1`: what the build defined, never what a test's
 * output could imitate. Undefined when ctest lists no such test.
 *
 * A test with no directory of its own gets the one of the CTestTestfile.cmake that
 * names it. Listed from a `copy` of those files, that is mapped back to `build`.
 */
export function registeredCommand(
  showOnly: unknown,
  name: string,
  copy: string,
  build: string,
): TestCommand | undefined {
  const tests = (showOnly as { tests?: unknown })?.tests;
  if (!Array.isArray(tests)) {
    throw new Error(
      'ctest --show-only=json-v1 printed no `tests` array: is this a configured build?',
    );
  }
  const test = tests.find((t) => (t as { name?: unknown })?.name === name) as
    | { command?: unknown; properties?: Array<{ name: string; value: unknown }> }
    | undefined;
  if (test === undefined) return undefined;
  const argv = test.command;
  const property = (key: string) => test.properties?.find((p) => p.name === key)?.value;
  const cwd = property('WORKING_DIRECTORY');
  if (!Array.isArray(argv) || argv.length === 0 || typeof cwd !== 'string') {
    throw new Error(`ctest registers no command or WORKING_DIRECTORY for '${name}'`);
  }
  const inCopy = cwd === copy || cwd.startsWith(`${copy}/`);
  const expressions = (property('PASS_REGULAR_EXPRESSION') ?? []) as string[];
  return {
    argv: argv as string[],
    cwd: inCopy ? build + cwd.slice(copy.length) : cwd,
    passes: expressions.map((expression) => new RegExp(expression)),
  };
}

export interface Overrun {
  name: string;
  /** Its CPU in the suite run; its wall time there for a test whose CPU no one recorded. */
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
 * which bounds no CPU for a test on several threads. A test whose CPU in the
 * suite is unknown is named in `unmeasured`, with its suite wall time: each is
 * run alone whatever that was.
 */
export async function overBudgetAlone(
  times: Map<string, number>,
  measure: (name: string) => Promise<Measurement>,
  exempt: Record<string, string> = EXEMPT,
  budget: number = BUDGET_SECONDS,
  unmeasured: Map<string, number> = new Map(),
): Promise<AloneOverrun[]> {
  const over: AloneOverrun[] = [];
  const candidates = [
    ...overBudget(times, exempt, budget),
    ...overBudget(unmeasured, exempt, Number.NEGATIVE_INFINITY),
  ];
  // One at a time: two re-runs side by side would be the load again.
  for (const { name, seconds } of candidates) {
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

/**
 * Run `argv` in `cwd` and measure it: wall seconds, and the CPU seconds the
 * process (all its threads) used, from its rusage.
 */
export async function measureCommand(
  argv: string[],
  cwd: string,
  deadlineSeconds = WALL_GUARD_SECONDS,
): Promise<Measurement & { code: number; stdout: string }> {
  using scratch = scratchDir('ulsp-test-measure-');
  const outputPath = join(scratch.dir, 'output');
  // A descendant can inherit the output descriptor. Wait only for the test
  // process to exit, so an inherited descriptor cannot extend the deadline.
  const output = await open(outputPath, 'w');
  try {
    const started = performance.now();
    const windows = process.platform === 'win32';
    const proc = Bun.spawn(argv, {
      cwd,
      env: process.env,
      detached: !windows,
      stdout: output.fd,
      stderr: output.fd,
    });
    let timedOut = false;
    const timer = setTimeout(() => {
      timedOut = true;
      if (windows) {
        const kill = Bun.spawnSync(['taskkill', '/PID', String(proc.pid), '/T', '/F'], {
          stdout: 'ignore',
          stderr: 'ignore',
        });
        if (kill.exitCode !== 0) proc.kill('SIGKILL');
      } else {
        try {
          process.kill(-proc.pid, 'SIGKILL');
        } catch (error) {
          if ((error as NodeJS.ErrnoException).code !== 'ESRCH') proc.kill('SIGKILL');
        }
      }
    }, deadlineSeconds * 1000);
    const code = await track(proc, proc.exited).finally(() => clearTimeout(timer));
    const wall = (performance.now() - started) / 1000;
    const usage = proc.resourceUsage();
    if (usage === undefined) throw new Error(`no rusage for ${argv[0]}: cannot judge its CPU time`);
    const cpu = Number(usage.cpuTime.total) / 1e6;
    if (timedOut) throw new WallGuardError(argv.join(' '), deadlineSeconds, { wall, cpu });
    const stdout = await Bun.file(outputPath).text();
    return { wall, cpu, code, stdout };
  } finally {
    await output.close();
  }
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
