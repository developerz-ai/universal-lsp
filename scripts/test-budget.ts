#!/usr/bin/env bun
/**
 * Fails when a test of the last dev ctest run took longer than the per-test
 * budget (scripts/lib/test-budget.ts). Run after `ctest --preset dev`, by
 * bin/check and by CI's build job.
 *
 * Fix, in order: make the test cheaper (inject the clock, share the fixture,
 * shrink an input whose size is not the property); split it so ctest runs the
 * halves on two cores; only then name it in EXEMPT with the reason.
 */
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok } from './lib/log.ts';
import { BUDGET_SECONDS, overBudget, parseLastTestLog } from './lib/test-budget.ts';

const build = `${REPO_ROOT}/build/dev`;
const times = parseLastTestLog(await Bun.file(`${build}/Testing/Temporary/LastTest.log`).text());
const over = overBudget(times);
if (over.length === 0) {
  const slowest = Math.max(...times.values());
  ok(`${times.size} tests within ${BUDGET_SECONDS}s each (slowest ${slowest.toFixed(2)}s)`);
  process.exit(0);
}
fail(`${over.length} test(s) over the ${BUDGET_SECONDS}s per-test budget:`);
for (const { name, seconds } of over) console.error(`   ${seconds.toFixed(2)}s  ${name}`);
console.error(
  '\nMake it cheaper (fake clock, shared fixture, smaller input), or split it. Only when its ' +
    'cost IS the property, name it in EXEMPT (scripts/lib/test-budget.ts) with the reason.',
);
process.exit(1);
