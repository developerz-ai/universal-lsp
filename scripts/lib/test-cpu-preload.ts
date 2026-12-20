/**
 * Preloaded by the gate's script-tests step (`bun test --preload`): records the CPU each test
 * burns (test-cpu.ts), for script-test-budget.ts.
 */
import { afterEach, beforeEach, expect } from 'bun:test';
import { join, relative } from 'node:path';

import { REPO_ROOT } from './git.ts';
import { cpuSeconds, SCRIPT_TESTS_CPU_DIR, writeRecord } from './test-cpu.ts';

const dir = join(REPO_ROOT, SCRIPT_TESTS_CPU_DIR);
let started = { at: 0, cpu: 0 };

beforeEach(() => {
  started = { at: Date.now(), cpu: cpuSeconds() };
});

afterEach(() => {
  const cpu = cpuSeconds() - started.cpu;
  const { testPath, currentTestName } = expect.getState() as {
    testPath: string;
    currentTestName: string;
  };
  writeRecord(dir, {
    file: relative(REPO_ROOT, testPath),
    name: currentTestName,
    cpu,
    at: started.at,
  });
});
