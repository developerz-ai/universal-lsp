#!/usr/bin/env bun
/**
 * Fails when a test of the last dev ctest run took longer than the per-test
 * budget (scripts/lib/test-budget.ts) there AND when run again alone, one at
 * a time, with the command ctest recorded. Run after `ctest --preset dev`, by bin/check and by
 * CI's build job.
 *
 * Fix, in order: make the test cheaper (inject the clock, share the fixture,
 * shrink an input whose size is not the property); split it so ctest runs the
 * halves on two cores; only then name it in EXEMPT with the reason.
 */
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import {
  BUDGET_SECONDS,
  overBudget,
  overBudgetAlone,
  parseLastTestLog,
  parseTestCommands,
} from './lib/test-budget.ts';

const build = `${REPO_ROOT}/build/dev`;
const log = await Bun.file(`${build}/Testing/Temporary/LastTest.log`).text();
const times = parseLastTestLog(log);
const commands = parseTestCommands(log);

/**
 * Wall seconds of one test run again by itself, with the command and
 * directory ctest used. Run directly, not through ctest: LastTest.log stays
 * the suite's, whatever else runs in the build meanwhile. It must pass again.
 */
async function aloneSeconds(name: string): Promise<number> {
  const command = commands.get(name);
  if (command === undefined) throw new Error(`LastTest.log records no command for '${name}'`);
  step(`re-running alone: ${name}`);
  const started = performance.now();
  const result = await run(command.argv, command.cwd);
  const seconds = (performance.now() - started) / 1000;
  if (result.code !== 0) {
    throw new Error(
      `'${name}' did not pass when re-run alone (exit ${result.code}):\n${result.stdout}`,
    );
  }
  return seconds;
}

const over = await overBudgetAlone(times, aloneSeconds);
if (over.length === 0) {
  const slowest = Math.max(...times.values());
  const rerun = overBudget(times).length;
  const note = rerun > 0 ? `; ${rerun} over it in the run were within it alone` : '';
  ok(`${times.size} tests within ${BUDGET_SECONDS}s each (slowest ${slowest.toFixed(2)}s${note})`);
  process.exit(0);
}
fail(`${over.length} test(s) over the ${BUDGET_SECONDS}s per-test budget, in the run and alone:`);
for (const { name, seconds, alone } of over) {
  console.error(`   ${seconds.toFixed(2)}s (alone ${alone.toFixed(2)}s)  ${name}`);
}
console.error(
  '\nMake it cheaper (fake clock, shared fixture, smaller input), or split it. Only when its ' +
    'cost IS the property, name it in EXEMPT (scripts/lib/test-budget.ts) with the reason.',
);
process.exit(1);
