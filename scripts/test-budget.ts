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
  overBudget,
  overBudgetAlone,
  parseLastTestLog,
  registeredCommand,
  type TestCommand,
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

/** Wall seconds of one test run again by itself, with its registered command. It must pass. */
async function aloneSeconds(name: string): Promise<number> {
  const command = await registered(name);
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
