#!/usr/bin/env bun
/**
 * The gate's test step: `ctest <args>` as a run of its own, whose per-test CPU records
 * (lib/ctest-cpu.ts) test-budget.ts judges. It empties the build tree's records and stamps
 * the run with an id every test gets in ULSP_TEST_CPU_RUN, so the budget reads this run's
 * records and no earlier one's. When ctest passes it keeps ctest's log beside them: a later
 * plain ctest rewrites LastTest.log, never the run's own. ctest run any other way records
 * nothing.
 *
 *   bun run scripts/ctest.ts --preset dev [ctest args…]
 */
import { join } from 'node:path';

import { attach } from './lib/cmd.ts';
import { CTEST_CPU_RUN_ENV, finishRun, startRun } from './lib/ctest-cpu.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail } from './lib/log.ts';

const args = process.argv.slice(2);
const preset = args[args.indexOf('--preset') + 1];
if (!args.includes('--preset') || preset === undefined) {
  fail('scripts/ctest.ts: --preset <name> is required: it names the build tree the run records in');
  process.exit(2);
}
const build = join(REPO_ROOT, 'build', preset);
const run = startRun(build);
process.env[CTEST_CPU_RUN_ENV] = run;
const code = await attach(['ctest', ...args], REPO_ROOT);
if (code === 0) finishRun(build, run);
process.exit(code);
