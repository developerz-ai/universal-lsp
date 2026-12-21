#!/usr/bin/env bun
/**
 * The gate's script-tests step: `bun test <args>` with the JUnit report and the per-test CPU
 * records (lib/test-cpu.ts) that script-test-budget.ts judges. It empties their directory and
 * stamps the run with an id every test process gets and every record carries, so the budget
 * reads this run's records and no earlier one's. One run at a time per checkout: see
 * SCRIPT_TESTS_TREE.
 */
import { mkdirSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { attach } from './lib/cmd.ts';
import { SCRIPT_TESTS_DIR, SCRIPT_TESTS_REPORT, SCRIPT_TESTS_TREE } from './lib/gate.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail } from './lib/log.ts';
import { assertCpuAccounting, RUN_ENV, SCRIPT_TESTS_RUN } from './lib/test-cpu.ts';
import { lockTree } from './lib/tree-lock.ts';

try {
  assertCpuAccounting();
} catch (error) {
  fail((error as Error).message);
  process.exit(1);
}
// Held to exit, as the kernel drops it then; bin/check already holds it through the budget.
using _lock = await lockTree(SCRIPT_TESTS_TREE, 'scripts/script-tests.ts');
rmSync(join(REPO_ROOT, SCRIPT_TESTS_DIR), { recursive: true, force: true });
mkdirSync(join(REPO_ROOT, SCRIPT_TESTS_DIR), { recursive: true });
const run = crypto.randomUUID();
writeFileSync(join(REPO_ROOT, SCRIPT_TESTS_RUN), run);
process.env[RUN_ENV] = run;
process.exit(
  await attach(
    [
      'bun',
      'test',
      ...process.argv.slice(2),
      '--preload',
      './scripts/lib/test-cpu-preload.ts',
      '--reporter=junit',
      `--reporter-outfile=${SCRIPT_TESTS_REPORT}`,
    ],
    REPO_ROOT,
  ),
);
