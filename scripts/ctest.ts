#!/usr/bin/env bun
/**
 * The gate's test step: `ctest <args>` as a run of its own, whose per-test CPU records
 * (lib/ctest-cpu.ts) test-budget.ts judges. It empties the build tree's records and stamps
 * the run with an id every test gets in ULSP_TEST_CPU_RUN, so the budget reads this run's
 * records and no earlier one's. What the run ran and its report go to files of its own beside
 * them, kept only when ctest passes: a plain ctest beside it rewrites LastTest.log, never
 * those. ctest run any other way records nothing.
 *
 *   bun run scripts/ctest.ts --preset dev [ctest args…]
 */
import { join } from 'node:path';

import { attach, run as capture } from './lib/cmd.ts';
import { CTEST_CPU_RUN_ENV, finishRun, keepTests, reportArgs, startRun } from './lib/ctest-cpu.ts';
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
const listed = await capture(['ctest', ...args, '--show-only=json-v1'], REPO_ROOT);
if (listed.code !== 0) {
  fail(
    `scripts/ctest.ts: ctest --show-only=json-v1 failed (exit ${listed.code}): ${listed.stderr}`,
  );
  process.exit(listed.code);
}
keepTests(build, run, listed.stdout);
const code = await attach(['ctest', ...args, ...reportArgs(build, run)], REPO_ROOT);
if (code === 0) finishRun(build, run);
process.exit(code);
