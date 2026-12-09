#!/usr/bin/env bun
/**
 * Fails when a test of the last dev ctest run took longer than the per-test
 * budget (scripts/lib/test-budget.ts) there AND when run again alone, one at
 * a time, with the command ctest registered for it. Run after `ctest --preset dev`, by bin/check and by
 * CI's build job.
 *
 * Fix, in order: make the test cheaper (inject the clock, share the fixture,
 * shrink an input whose size is not the property); split it so ctest runs the
 * halves on two cores; only then name it in EXEMPT with the reason.
 */
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import {
  BUDGET_SECONDS,
  type Measurement,
  measureCommand,
  overBudget,
  overBudgetAlone,
  parseLastTestLog,
  registeredCommand,
  type TestCommand,
  WALL_GUARD_SECONDS,
} from './lib/test-budget.ts';

const build = `${REPO_ROOT}/build/dev`;
const times = parseLastTestLog(await Bun.file(`${build}/Testing/Temporary/LastTest.log`).text());

/**
 * What ctest registered for `name`. `ctest --show-only` rewrites the
 * LastTest.log of the tree it runs in, so it runs in a scratch copy of the
 * build's CTestTestfile.cmake files: their includes name the build's own
 * discovery files by absolute path, so the copy lists the same tests.
 */
async function registered(name: string): Promise<TestCommand> {
  const scratch = await mkdtemp(join(tmpdir(), 'ulsp-test-budget-'));
  try {
    for await (const file of new Bun.Glob('**/CTestTestfile.cmake').scan({ cwd: build })) {
      await Bun.write(join(scratch, file), Bun.file(join(build, file)));
    }
    const exact = `^${name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}$`;
    const listed = await run(['ctest', '--test-dir', scratch, '--show-only=json-v1', '-R', exact]);
    if (listed.code !== 0) throw new Error(`ctest --show-only failed: ${listed.stderr.trim()}`);
    const command = registeredCommand(JSON.parse(listed.stdout), name);
    if (command === undefined) throw new Error(`ctest registers no test named '${name}'`);
    return command;
  } finally {
    await rm(scratch, { recursive: true, force: true });
  }
}

/** One test run again by itself, with its registered command: wall and CPU time. It must pass. */
async function alone(name: string): Promise<Measurement> {
  const command = await registered(name);
  step(`re-running alone: ${name}`);
  const result = await measureCommand(command.argv, command.cwd);
  if (result.code !== 0) {
    throw new Error(
      `'${name}' did not pass when re-run alone (exit ${result.code}):\n${result.stdout}`,
    );
  }
  return result;
}

const over = await overBudgetAlone(times, alone);
if (over.length === 0) {
  const slowest = Math.max(...times.values());
  const rerun = overBudget(times).length;
  const note = rerun > 0 ? `; ${rerun} over it in wall time were within it in CPU alone` : '';
  ok(`${times.size} tests within ${BUDGET_SECONDS}s each (slowest ${slowest.toFixed(2)}s${note})`);
  process.exit(0);
}
fail(
  `${over.length} test(s) over the ${BUDGET_SECONDS}s per-test CPU budget, or the ` +
    `${WALL_GUARD_SECONDS}s wall hang guard, when run alone:`,
);
for (const { name, seconds, wall, cpu } of over) {
  console.error(
    `   ${cpu.toFixed(2)}s CPU, ${wall.toFixed(2)}s wall alone (${seconds.toFixed(2)}s in the run)  ${name}`,
  );
}
console.error(
  '\nMake it cheaper (fake clock, shared fixture, smaller input), or split it. Only when its ' +
    'cost IS the property, name it in EXEMPT (scripts/lib/test-budget.ts) with the reason.',
);
process.exit(1);
