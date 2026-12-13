#!/usr/bin/env bun
import { realpathSync } from 'node:fs';
import { join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import { scratchDir } from './lib/scratch.ts';
import {
  BUDGET_SECONDS,
  describeOverrun,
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

/**
 * What ctest registered for `name`. `ctest --show-only` rewrites the
 * LastTest.log of the tree it runs in, so it runs in a scratch copy of the
 * build's CTestTestfile.cmake files: their includes name the build's own
 * discovery files by absolute path, so the copy lists the same tests.
 */
async function registered(name: string): Promise<TestCommand> {
  using scratch = scratchDir('ulsp-test-budget-');
  for await (const file of new Bun.Glob('**/CTestTestfile.cmake').scan({ cwd: build })) {
    await Bun.write(join(scratch.dir, file), Bun.file(join(build, file)));
  }
  const exact = `^${name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}$`;
  const listed = await run([
    'ctest',
    '--test-dir',
    scratch.dir,
    '--show-only=json-v1',
    '-R',
    exact,
  ]);
  if (listed.code !== 0) throw new Error(`ctest --show-only failed: ${listed.stderr.trim()}`);
  const command = registeredCommand(
    JSON.parse(listed.stdout),
    name,
    realpathSync(scratch.dir), // As ctest prints it.
    build,
  );
  if (command === undefined) throw new Error(`ctest registers no test named '${name}'`);
  return command;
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

async function main(): Promise<number> {
  const log = `${build}/Testing/Temporary/LastTest.log`;
  const times = parseLastTestLog(await Bun.file(log).text());
  const over = await overBudgetAlone(times, alone);
  if (over.length === 0) {
    const slowest = Math.max(...times.values());
    const rerun = overBudget(times).length;
    const note = rerun > 0 ? `; ${rerun} over it in wall time were within it in CPU alone` : '';
    ok(
      `${times.size} tests within ${BUDGET_SECONDS}s each (slowest ${slowest.toFixed(2)}s${note})`,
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
  fail(`per-test time budget: ${(error as Error).message}`);
  process.exit(1);
}
