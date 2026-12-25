/**
 * Preloaded by the gate's script-tests step (scripts/script-tests.ts): records the CPU each
 * test burns (test-cpu.ts), for script-test-budget.ts. One test at a time per process: what a
 * process burns while two tests overlap (`test.concurrent`) belongs to neither alone, so an
 * overlapping test fails here instead of being judged by a share of its cost.
 *
 * Naming a test needs `expect.getState()`, added in Bun 1.5 and pinned in .bun-version. On an
 * older runner refuse once, at preload, with that fact: unnamed CPU records cannot be judged.
 */
import { afterEach, beforeEach, expect } from 'bun:test';
import { readFileSync } from 'node:fs';
import { join, relative } from 'node:path';

import { REPO_ROOT } from './git.ts';
import {
  cpuSeconds,
  RUN_ENV,
  SCRIPT_TESTS_CPU_DIR,
  TestCpuError,
  writeRecord,
} from './test-cpu.ts';

type TestState = { testPath?: string; currentTestName?: string };
const state = (expect as typeof expect & { getState?: () => TestState }).getState;
if (!state) {
  const pinned = readFileSync(join(REPO_ROOT, '.bun-version'), 'utf8').trim();
  throw new TestCpuError(
    `Bun ${Bun.version} has no expect.getState(): run the gate's script-tests step with ` +
      `Bun ${pinned} (.bun-version), which names tests in its JUnit report`,
  );
}
const getState = state.bind(expect);

const run = process.env[RUN_ENV];
if (!run)
  throw new TestCpuError(
    `${RUN_ENV} is unset: preload test-cpu-preload.ts only through scripts/script-tests.ts`,
  );
const dir = join(REPO_ROOT, SCRIPT_TESTS_CPU_DIR);
/** The test running now, and the CPU used when it started. */
let current: { name: string; cpu: number } | undefined;

/** The running test's file and full name, as bun names it. */
function running(): { testPath: string; currentTestName: string } {
  const { testPath, currentTestName } = getState();
  if (!testPath || !currentTestName)
    throw new TestCpuError(
      `bun names no running test (${testPath ?? '?'}): test.concurrent runs tests side by ` +
        'side, and their CPU cannot be told apart. Make it a plain test.',
    );
  return { testPath, currentTestName };
}

beforeEach(() => {
  const { currentTestName } = running();
  if (current)
    throw new TestCpuError(
      `'${currentTestName}' started while '${current.name}' still runs (test.concurrent): ` +
        'their CPU cannot be told apart. Make them plain tests.',
    );
  current = { name: currentTestName, cpu: cpuSeconds() };
});

afterEach(() => {
  const { testPath, currentTestName } = running();
  if (current?.name !== currentTestName)
    throw new TestCpuError(`'${currentTestName}' ended, but '${current?.name}' was running`);
  const cpu = cpuSeconds() - current.cpu;
  current = undefined;
  writeRecord(dir, { file: relative(REPO_ROOT, testPath), name: currentTestName, cpu, run });
});
