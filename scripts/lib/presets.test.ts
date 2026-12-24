import { describe, expect, it } from 'bun:test';

import { fixture } from './fixture.ts';
import { REPO_ROOT } from './git.ts';
import { testPreset } from './presets.ts';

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
    // with no `jobs` follows CTEST_PARALLEL_LEVEL, which bin/dev and bin/check take
    // from the memory budget (mem-budget.ts), else the core count, as in CI.
    const file = (await Bun.file(`${REPO_ROOT}/CMakePresets.json`).json()) as {
      testPresets: TestPreset[];
    };
    const unbounded = file.testPresets.filter((p) => p.execution?.jobs === 0).map((p) => p.name);
    expect(unbounded).toEqual([]);
  });

  it('says of each test preset what scripts/ctest.ts has to do', async () => {
    const file = (await Bun.file(`${REPO_ROOT}/CMakePresets.json`).json()) as {
      testPresets: TestPreset[];
    };
    for (const { name } of file.testPresets) expect((await testPreset(name)).tree).toBe(name);
    expect(await testPreset('tsan')).toEqual({
      tree: 'tsan',
      environment: { TSAN_OPTIONS: `halt_on_error=1:suppressions=${REPO_ROOT}/cmake/tsan.supp` },
      jobs: 4,
    });
    await expect(testPreset('nope')).rejects.toThrow("no test preset 'nope'");
  });

  it('refuses a test preset that asks for what scripts/ctest.ts would not do', async () => {
    const plain = {
      name: 'dev',
      configurePreset: 'dev',
      output: { outputOnFailure: true },
      execution: { noTestsAction: 'error' },
    };
    const asked = async (over: object) => {
      const fx = await fixture({
        'CMakePresets.json': JSON.stringify({ testPresets: [{ ...plain, ...over }] }),
      });
      return testPreset('dev', fx.root);
    };
    expect(await asked({})).toEqual({ tree: 'dev', environment: {} });
    for (const [over, named] of [
      [{ filter: { include: { label: 'unit' } } }, '(filter)'],
      [{ execution: { noTestsAction: 'error', timeout: 60 } }, '(timeout)'],
      [{ environment: { HOME: '$env{HOME}' } }, '(environment.HOME)'],
      [{ environment: { TREE: '$penv{TREE}' } }, '(environment.TREE)'],
      [{ execution: { noTestsAction: 'error', stopOnFailure: true } }, "'dev' says"],
      [{ execution: {} }, "'dev' says"],
    ] as const)
      await expect(asked(over)).rejects.toThrow(named);
  });
});
