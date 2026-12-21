#!/usr/bin/env bun
import { availableParallelism } from 'node:os';

import { SCRIPT_TESTS_REPORT, SCRIPT_TESTS_TREE } from './lib/gate.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import {
  aloneArgv,
  parseJunit,
  SCRIPT_BUDGET_SECONDS,
  SCRIPT_EXEMPT,
  staleExemptions,
  suiteCpu,
} from './lib/script-test-budget.ts';
import {
  describeOverrun,
  type Measurement,
  measureCommand,
  overBudget,
  overBudgetAlone,
  WALL_GUARD_SECONDS,
} from './lib/test-budget.ts';
import { readRecords, SCRIPT_TESTS_CPU_DIR, SCRIPT_TESTS_RUN } from './lib/test-cpu.ts';
import { lockTree } from './lib/tree-lock.ts';

async function main(): Promise<number> {
  // No script-tests run may empty the directory while this reads it (gate.ts).
  using _lock = await lockTree(SCRIPT_TESTS_TREE, 'scripts/script-test-budget.ts');
  const tests = parseJunit(await Bun.file(`${REPO_ROOT}/${SCRIPT_TESTS_REPORT}`).text());
  const stale = staleExemptions(tests);
  if (stale.length > 0)
    throw new Error(
      `SCRIPT_EXEMPT (scripts/lib/script-test-budget.ts) names tests its file no longer has: ` +
        `${stale.join('; ')}. Fix: drop or rename the entry.`,
    );
  // The run scripts/script-tests.ts stamped the report's directory with.
  const run = (await Bun.file(`${REPO_ROOT}/${SCRIPT_TESTS_RUN}`).text()).trim();
  // CPU, not wall: wall time bounds no CPU, as a test may run a build on every core.
  const times = suiteCpu(tests, readRecords(`${REPO_ROOT}/${SCRIPT_TESTS_CPU_DIR}`, run));
  /** One test run again by itself: wall and CPU time. It must pass. */
  const alone = async (key: string): Promise<Measurement> => {
    step(`re-running alone: ${key}`);
    const test = tests.get(key);
    if (test === undefined) throw new Error(`${SCRIPT_TESTS_REPORT} names no test '${key}'`);
    const result = await measureCommand(aloneArgv(test), REPO_ROOT);
    if (result.code !== 0)
      throw new Error(
        `'${key}' did not pass when re-run alone (exit ${result.code}):\n${result.stdout}`,
      );
    return result;
  };
  const over = await overBudgetAlone(times, alone, SCRIPT_EXEMPT, SCRIPT_BUDGET_SECONDS);
  if (over.length === 0) {
    const costliest = Math.max(...times.values());
    const rerun = overBudget(times, SCRIPT_EXEMPT, SCRIPT_BUDGET_SECONDS).length;
    const note = rerun > 0 ? `; ${rerun} over it in the suite were within it alone` : '';
    ok(
      `${times.size} script tests within ${SCRIPT_BUDGET_SECONDS}s CPU each ` +
        `(costliest ${costliest.toFixed(2)}s CPU in the suite${note})`,
    );
    return 0;
  }
  fail(
    `${over.length} script test(s) over the ${SCRIPT_BUDGET_SECONDS}s per-test CPU budget, or ` +
      `the ${WALL_GUARD_SECONDS}s wall hang guard, when run alone:`,
  );
  const cores = availableParallelism();
  for (const o of over) console.error(`   ${describeOverrun(o, cores, SCRIPT_BUDGET_SECONDS)}`);
  console.error(
    '\nMake it cheaper (a one-line input, a fixture file in place of a compiler run, one shared ' +
      'build in beforeAll), or split it. Only when its cost IS the property, name it in ' +
      'SCRIPT_EXEMPT (scripts/lib/script-test-budget.ts) with the reason.',
  );
  return 1;
}

try {
  process.exit(await main());
} catch (error) {
  // Every message here names the test and the fix; a stack trace would bury it.
  fail(`script test budget: ${(error as Error).message}`);
  process.exit(1);
}
