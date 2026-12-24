#!/usr/bin/env bun
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import {
  BUDGET_SECONDS,
  describeOverrun,
  type Measurement,
  overBudget,
  overBudgetAlone,
  WALL_GUARD_SECONDS,
  WallGuardError,
} from './lib/test-budget.ts';
import { assertCpuAccounting } from './lib/test-cpu.ts';
import { runProcess } from './lib/test-process.ts';
import { lastRun } from './lib/test-run.ts';
import { verdictAlone } from './lib/test-runner.ts';

async function main(): Promise<number> {
  // Windows cannot tell a test's CPU: refused, never half-judged.
  assertCpuAccounting();
  const ran = lastRun(`${REPO_ROOT}/build/dev`);
  // CPU, not wall: wall time bounds no CPU, as a test may run a pool on every core.
  const cpu = new Map<string, number>();
  for (const { test, cpu: used } of ran) {
    if (used === undefined) throw new Error(`the run says no CPU of '${test.name}'`);
    cpu.set(test.name, used);
  }
  const tests = new Map(ran.map(({ test }) => [test.name, test]));

  /** One test run again by itself: wall and CPU time. It must pass. */
  const alone = async (name: string): Promise<Measurement> => {
    const test = tests.get(name);
    if (test === undefined) throw new Error(`the run has no '${name}'`);
    step(`re-running alone: ${name}`);
    const result = await runProcess([test], {}, [], WALL_GUARD_SECONDS);
    const { wall, cpu = Number.NaN } = result;
    if (result.hung) throw new WallGuardError(name, WALL_GUARD_SECONDS, { wall, cpu });
    const { outcome, why } = verdictAlone(test, result);
    if (outcome === 'failed')
      throw new Error(`'${name}' did not pass when re-run alone (${why}):\n${result.output}`);
    return { wall, cpu };
  };

  const over = await overBudgetAlone(cpu, alone);
  if (over.length === 0) {
    const costliest = Math.max(...cpu.values());
    const rerun = overBudget(cpu).length;
    const note = rerun > 0 ? `; ${rerun} over it in the suite were within it alone` : '';
    ok(
      `${ran.length} tests within ${BUDGET_SECONDS}s CPU each (costliest ` +
        `${costliest.toFixed(2)}s CPU in the suite${note})`,
    );
    return 0;
  }
  fail(
    `${over.length} test(s) over the ${BUDGET_SECONDS}s per-test CPU budget, or the ` +
      `${WALL_GUARD_SECONDS}s wall hang guard, when run alone:`,
  );
  for (const overrun of over) console.error(`   ${describeOverrun(overrun)}`);
  console.error(
    '\nMake it cheaper (fake clock, shared fixture, smaller input), or split it. Only when its ' +
      'cost IS the property, name it in EXEMPT (scripts/lib/test-budget.ts) with the reason.',
  );
  return 1;
}

try {
  process.exit(await main());
} catch (error) {
  // Every message here names the test and the fix; a stack trace would bury it.
  fail(`per-test CPU budget: ${(error as Error).message}`);
  process.exit(1);
}
