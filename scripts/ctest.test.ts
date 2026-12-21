import { describe, expect, it } from 'bun:test';
import { chmodSync, rmSync } from 'node:fs';
import { join } from 'node:path';

import { CTEST_LAST_LOG, recordedRun, recordFile } from './lib/ctest-cpu.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';

/**
 * A stand-in for ctest: writes `$FAKE_LOG` as the tree's LastTest.log and, in a recorded run
 * only, the record cpu_record.cpp would write for Pool.Spins, burning `$FAKE_CPU` seconds.
 */
const FAKE_CTEST = `#!/bin/sh
build="$FAKE_BUILD"
mkdir -p "$build/Testing/Temporary"
cp "$FAKE_LOG" "$build/${CTEST_LAST_LOG}"
if [ -n "$ULSP_TEST_CPU_RUN" ]; then
  dir="$build/Testing/cpu/engine_pool_test/$ULSP_TEST_CPU_RUN"
  mkdir -p "$dir"
  printf '{"filter":"Pool.Spins","cpu":%s}\\n' "$FAKE_CPU" > "$dir/${recordFile('Pool.Spins')}"
fi
`;

const logOf = (wall: number) =>
  '1/1 Test: engine_pool_test.Pool.Spins\n' +
  'Command: "/build/tests/engine/engine_pool_test" "--gtest_filter=Pool.Spins"\n' +
  `Test time = ${wall.toFixed(2)} sec\n`;

describe('scripts/ctest.ts', () => {
  // A plain `ctest --preset dev` after the recorded run rewrites LastTest.log and leaves the
  // run id and its records as they were: the budget must not grade that log by them.
  it('keeps its own log: a later plain ctest run is never graded with its CPU', async () => {
    using scratch = scratchDir('ulsp-ctest-driver-');
    const preset = `ctest-driver-test-${crypto.randomUUID()}`;
    const build = join(REPO_ROOT, 'build', preset);
    try {
      const fake = join(scratch.dir, 'ctest');
      await Bun.write(fake, FAKE_CTEST);
      chmodSync(fake, 0o755);
      const recorded = logOf(3);
      await Bun.write(join(scratch.dir, 'recorded.log'), recorded);
      const env = {
        ...process.env,
        PATH: `${scratch.dir}:${process.env.PATH ?? ''}`,
        FAKE_BUILD: build,
        FAKE_CPU: '12.5',
      };
      const driver = Bun.spawn(['bun', 'run', 'scripts/ctest.ts', '--preset', preset], {
        cwd: REPO_ROOT,
        env: { ...env, FAKE_LOG: join(scratch.dir, 'recorded.log') },
        stdout: 'pipe',
        stderr: 'pipe',
      });
      expect(await driver.exited).toBe(0);

      // The plain run: no run id handed to its tests, so it records nothing.
      await Bun.write(join(scratch.dir, 'plain.log'), logOf(40));
      const plain = Bun.spawn([fake, '--preset', preset], {
        env: { ...env, ULSP_TEST_CPU_RUN: '', FAKE_LOG: join(scratch.dir, 'plain.log') },
      });
      expect(await plain.exited).toBe(0);
      expect(await Bun.file(join(build, CTEST_LAST_LOG)).text()).toBe(logOf(40));

      const run = recordedRun(build);
      expect(run.log).toBe(recorded);
      expect(run.read('engine_pool_test', 'Pool.Spins')).toEqual({
        filter: 'Pool.Spins',
        cpu: 12.5,
      });
    } finally {
      rmSync(build, { recursive: true, force: true });
    }
  });
});
