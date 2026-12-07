import { describe, expect, it } from 'bun:test';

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
});
