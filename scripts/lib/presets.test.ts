import { describe, expect, it } from 'bun:test';
import { spawnSync } from 'node:child_process';
import { chmodSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { REPO_ROOT } from './git.ts';

interface TestPreset {
  name: string;
  execution?: { jobs?: number };
}

describe('CMakePresets.json', () => {
  it('the memory-bound test presets cap ctest workers', async () => {
    // `jobs: 0` is unbounded from CMake 3.29 on: every test starts at once.
    // dev-lite exists for a low-RAM box, and a TSan process costs several
    // times its plain footprint — both need a number.
    const file = (await Bun.file(`${REPO_ROOT}/CMakePresets.json`).json()) as {
      testPresets: TestPreset[];
    };
    const jobs = (name: string) => file.testPresets.find((p) => p.name === name)?.execution?.jobs;

    for (const name of ['dev-lite', 'tsan']) {
      expect(jobs(name)).toBeGreaterThan(0);
    }
  });

  it('no test preset runs every test at once', async () => {
    // `jobs: 0` started all ~800 ASan tests together on the 4-core CI runner;
    // memory ran out and the runner was shut down mid-suite (exit 143). A preset
    // with no `jobs` follows CTEST_PARALLEL_LEVEL: bin/dev and bin/check derive
    // it from the effective memory cap (scripts/lib/mem-budget.ts), while CI
    // still sets it to the core count.
    const file = (await Bun.file(`${REPO_ROOT}/CMakePresets.json`).json()) as {
      testPresets: TestPreset[];
    };
    const unbounded = file.testPresets.filter((p) => p.execution?.jobs === 0).map((p) => p.name);
    expect(unbounded).toEqual([]);
  });
});

describe('bin/dev worker overrides', () => {
  it('preserves either override independently when invoking build and test', () => {
    const dir = mkdtempSync(join(tmpdir(), 'dev-workers-'));
    try {
      for (const command of ['cmake', 'ctest']) {
        const path = join(dir, command);
        writeFileSync(
          path,
          '#!/bin/sh\nprintf "%s %s\\n" "$CTEST_PARALLEL_LEVEL" "$CMAKE_BUILD_PARALLEL_LEVEL"\n',
        );
        chmodSync(path, 0o755);
      }
      for (const overrides of [
        { CTEST_PARALLEL_LEVEL: '731', CMAKE_BUILD_PARALLEL_LEVEL: undefined },
        { CTEST_PARALLEL_LEVEL: undefined, CMAKE_BUILD_PARALLEL_LEVEL: '739' },
      ]) {
        const result = spawnSync(`${REPO_ROOT}/bin/dev`, ['test'], {
          encoding: 'utf8',
          env: { ...process.env, ...overrides, PATH: `${dir}:${process.env.PATH}` },
        });
        expect(result.status).toBe(0);
        const lines = result.stdout.trim().split('\n');
        expect(lines).toHaveLength(2);
        for (const line of lines) {
          const [ctest, cmake] = line.split(' ');
          expect(Number(ctest)).toBeGreaterThan(0);
          expect(Number(cmake)).toBeGreaterThan(0);
          if (overrides.CTEST_PARALLEL_LEVEL) expect(ctest).toBe(overrides.CTEST_PARALLEL_LEVEL);
          if (overrides.CMAKE_BUILD_PARALLEL_LEVEL)
            expect(cmake).toBe(overrides.CMAKE_BUILD_PARALLEL_LEVEL);
        }
      }
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
});
