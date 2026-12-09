/**
 * The per-test wall-time budget: no test in the dev suite may take longer than
 * BUDGET_SECONDS, unless EXEMPT below names it and says why.
 *
 * WHY: ctest runs one process per test across every core, so the suite's wall
 * time is bounded below by its slowest test, and one 25 s test idles the other
 * cores for most of it. A budget checked on every run is what stops the next
 * one landing unnoticed: green is green, and nobody reads the timings.
 *
 * Read from what ctest already writes: Testing/Temporary/LastTest.log, the
 * times of the last run.
 *
 * MEASURED ALONE: a suite run's wall time is the test's cost plus whatever else
 * held the cores — its siblings at -j nproc, another checkout's build. Each
 * test over the budget there is run again by itself, and only that time is
 * judged. A test slow on its own still fails, every time; one that only
 * looked slow beside a loaded machine (10.3 s in a parallel gate, 3.5 s
 * alone) no longer fails a gate for the machine's sake.
 */

/**
 * Seconds of wall time one test may take in the dev (Debug, unsanitized)
 * build at `-j nproc`. The slowest unlabelled test measured ~3 s on a 4-core
 * CI runner; the margin absorbs a noisy neighbour, not a slow test.
 */
export const BUDGET_SECONDS = 10;

/**
 * Tests allowed over the budget, by exact ctest name, each with the reason its
 * cost IS the property under test. Per test, never per suite: a suite-wide
 * exemption would let the next slow test hide beside the first.
 */
export const EXEMPT: Record<string, string> = {
  'engine_daemon_idle_test.DaemonIdleTest.FreshAndAfterEvictionTheDaemonIsOneBlockedThreadWithASmallHeap':
    'measures whether the idle daemon wakes at all, over two real 2.5 s quiet windows',
};

/**
 * name → seconds, in run order. Throws on a log that holds no timings.
 *
 * ctest writes a test's `Test time` line after its output, so within one
 * test's block the LAST such line is ctest's: one the test printed itself
 * comes earlier and is overwritten.
 */
export function parseLastTestLog(text: string): Map<string, number> {
  const times = new Map<string, number>();
  let current: string | undefined;
  for (const line of text.split('\n')) {
    const test = /^\d+\/\d+ Test: (.+)$/.exec(line);
    if (test) {
      current = test[1];
      continue;
    }
    const time = /^Test time =\s*([\d.]+) sec$/.exec(line);
    if (time && current !== undefined) times.set(current, Number(time[1]));
  }
  if (times.size === 0) {
    throw new Error(
      'LastTest.log holds no test timings: run `ctest --preset dev` first. ' +
        'An empty run proves nothing about the budget.',
    );
  }
  return times;
}

export interface TestCommand {
  argv: string[];
  cwd: string;
}

/**
 * name → the command and directory ctest ran it with, from the same log. The
 * budget re-runs an overrun from these itself: a ctest re-run would rewrite
 * LastTest.log, which another ctest run in the build may be writing too.
 *
 * Read only from a test's header, before its `Output:` line: a test that
 * prints `Command:` itself does not redirect the re-run. ctest writes each
 * argument between quotes, joined by `" "`, and escapes nothing, so the
 * arguments are split on that and taken verbatim (a backslash is a backslash).
 */
export function parseTestCommands(text: string): Map<string, TestCommand> {
  const commands = new Map<string, TestCommand>();
  let current: string | undefined;
  let argv: string[] | undefined;
  for (const line of text.split('\n')) {
    const test = /^\d+\/\d+ Test: (.+)$/.exec(line);
    if (test) {
      current = test[1];
      argv = undefined;
      continue;
    }
    if (current === undefined) continue;
    if (line === 'Output:') {
      current = undefined;
      continue;
    }
    const command = /^Command: "(.*)"$/.exec(line);
    if (command) {
      argv = (command[1] as string).split('" "');
      continue;
    }
    const directory = /^Directory: (.+)$/.exec(line);
    if (directory && argv !== undefined) {
      commands.set(current, { argv, cwd: directory[1] as string });
    }
  }
  return commands;
}

export interface Overrun {
  name: string;
  seconds: number;
}

export interface AloneOverrun extends Overrun {
  /** Wall seconds of the test run again with nothing else from the suite. */
  alone: number;
}

/**
 * Every unexempt test over the budget in the suite run AND again when
 * `measure` runs it alone, slowest first. Only suite overruns are re-run.
 */
export async function overBudgetAlone(
  times: Map<string, number>,
  measure: (name: string) => Promise<number>,
  exempt: Record<string, string> = EXEMPT,
): Promise<AloneOverrun[]> {
  const over: AloneOverrun[] = [];
  // One at a time: two re-runs side by side would be the load again.
  for (const { name, seconds } of overBudget(times, exempt)) {
    const alone = await measure(name);
    if (alone > BUDGET_SECONDS) over.push({ name, seconds, alone });
  }
  return over;
}

/** Every unexempt test over the budget, slowest first. */
export function overBudget(
  times: Map<string, number>,
  exempt: Record<string, string> = EXEMPT,
): Overrun[] {
  return [...times]
    .filter(([name, seconds]) => seconds > BUDGET_SECONDS && !(name in exempt))
    .map(([name, seconds]) => ({ name, seconds }))
    .sort((a, b) => b.seconds - a.seconds);
}
