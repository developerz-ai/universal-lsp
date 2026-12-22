import { describe, expect, it } from 'bun:test';
import { chmodSync, rmSync } from 'node:fs';
import { delimiter, join } from 'node:path';

import { recordedRun, recordFile } from './lib/ctest-cpu.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';

/** The one test the stand-in ctest knows. */
const TEST = 'engine_pool_test.Pool.Spins';

/**
 * A stand-in for ctest, run by bun: lists Pool.Spins for `--show-only=json-v1`; otherwise
 * writes the JUnit report `--output-junit` names (`$FAKE_WALL` seconds) and, in a recorded
 * run only, the record cpu_record.cpp would write (`$FAKE_CPU` seconds). As it ends, a plain
 * `ctest -R` beside it finishes and rewrites the tree's LastTest.log.
 */
const FAKE_CTEST = `#!/usr/bin/env bun
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
const args = process.argv.slice(2);
const env = process.env;
if (args.includes('--show-only=json-v1')) {
  console.log(JSON.stringify({ tests: [{ name: '${TEST}', command: [
    '/build/tests/engine/engine_pool_test', '--gtest_filter=Pool.Spins'] }] }));
  process.exit(0);
}
const junit = args.indexOf('--output-junit');
if (junit >= 0)
  writeFileSync(args[junit + 1], '<testsuite tests="1">' +
    '<testcase name="${TEST}" classname="${TEST}" time="' + env.FAKE_WALL + '" status="run">' +
    '<system-out>&lt;testcase name="${TEST}" time="99"&gt;</system-out></testcase></testsuite>');
if (env.ULSP_TEST_CPU_RUN) {
  const dir = join(env.FAKE_BUILD, 'Testing/cpu/engine_pool_test', env.ULSP_TEST_CPU_RUN);
  mkdirSync(dir, { recursive: true });
  writeFileSync(join(dir, '${recordFile('Pool.Spins')}'),
    JSON.stringify({ filter: 'Pool.Spins', cpu: Number(env.FAKE_CPU) }));
}
mkdirSync(join(env.FAKE_BUILD, 'Testing/Temporary'), { recursive: true });
writeFileSync(join(env.FAKE_BUILD, 'Testing/Temporary/LastTest.log'),
  '1/1 Test: ${TEST}\\nCommand: "/x/engine_pool_test" "--gtest_filter=Pool.Spins"\\n' +
  'Test time =  40.00 sec\\n');
`;

describe('scripts/ctest.ts', () => {
  // A plain `ctest -R` beside the recorded run rewrites LastTest.log, before or after the
  // recorded ctest exits: the budget must never grade that log by the run's records.
  it('keeps a report of its own: a plain ctest beside it is never graded with its CPU', async () => {
    using scratch = scratchDir('ulsp-ctest-driver-');
    const preset = `ctest-driver-test-${crypto.randomUUID()}`;
    const build = join(REPO_ROOT, 'build', preset);
    try {
      const fake = join(scratch.dir, 'ctest');
      await Bun.write(fake, FAKE_CTEST);
      chmodSync(fake, 0o755);
      // Where PATH finds no extensionless script (Windows), a .cmd launches the same one.
      await Bun.write(join(scratch.dir, 'ctest.cmd'), '@bun "%~dp0ctest" %*\r\n');
      const driver = Bun.spawn(['bun', 'run', 'scripts/ctest.ts', '--preset', preset], {
        cwd: REPO_ROOT,
        env: {
          ...process.env,
          PATH: `${scratch.dir}${delimiter}${process.env.PATH ?? ''}`,
          FAKE_BUILD: build,
          FAKE_WALL: '3',
          FAKE_CPU: '12.5',
        },
        stdout: 'pipe',
        stderr: 'pipe',
      });
      expect(await driver.exited).toBe(0);

      const run = recordedRun(build);
      expect([...run.wall]).toEqual([[TEST, 3]]);
      expect([...run.commands]).toEqual([
        [TEST, { suite: 'engine_pool_test', filter: 'Pool.Spins' }],
      ]);
      expect(run.read('engine_pool_test', 'Pool.Spins')).toEqual({
        filter: 'Pool.Spins',
        cpu: 12.5,
      });
    } finally {
      rmSync(build, { recursive: true, force: true });
    }
  });
});
