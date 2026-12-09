#!/usr/bin/env bun
/**
 * Fails when a test of the last dev ctest run took longer than the per-test
 * budget (scripts/lib/test-budget.ts) there AND when ctest runs it again
 * alone, one at a time. Run after `ctest --preset dev`, by bin/check and by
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
} from './lib/test-budget.ts';

const build = `${REPO_ROOT}/build/dev`;
const log = `${build}/Testing/Temporary/LastTest.log`;
const suiteLog = await Bun.file(log).text();
const times = parseLastTestLog(suiteLog);

/**
 * Seconds of one test run again by itself, by ctest: the same command,
 * directory and timing as the suite's. That run rewrites LastTest.log; the
 * suite's log is put back afterwards, pass or fail, so the next reader (or
 * this guard run again) still sees the whole suite. The test must pass again.
 */
async function aloneSeconds(name: string): Promise<number> {
  step(`re-running alone: ${name}`);
  const exact = `^${name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}$`;
  const result = await run(['ctest', '--test-dir', build, '-R', exact]);
  if (result.code !== 0) {
    throw new Error(`'${name}' did not pass when re-run alone:\n${result.stdout}`);
  }
  const seconds = parseLastTestLog(await Bun.file(log).text()).get(name);
  if (seconds === undefined) throw new Error(`re-running '${name}' ran no test of that name`);
  return seconds;
}

let over: Awaited<ReturnType<typeof overBudgetAlone>>;
try {
  over = await overBudgetAlone(times, aloneSeconds);
} finally {
  await Bun.write(log, suiteLog);
}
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
