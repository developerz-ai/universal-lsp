import { describe, expect, it } from 'bun:test';

import { GATE_STEPS } from './gate.ts';
import { narrowToFiles, scriptTestsFor } from './narrow.ts';

const tests = new Map([
  ['scripts/lib/pool.test.ts', "import { runPool } from './pool.ts';"],
  ['scripts/ci-parity.test.ts', 'Bun.file(`${REPO_ROOT}/.github/workflows/nightly.yml`)'],
  ['scripts/dz-cutover.test.ts', "const DOC = 'docs/engine/dz-cutover.md';"],
]);

describe('scriptTestsFor', () => {
  it('picks a given test, the sibling test of a given script, and tests that name a given file', () => {
    expect(
      scriptTestsFor(
        ['scripts/lib/pool.ts', 'scripts/dz-cutover.test.ts', '.github/workflows/nightly.yml'],
        tests,
      ),
    ).toEqual([
      'scripts/ci-parity.test.ts',
      'scripts/dz-cutover.test.ts',
      'scripts/lib/pool.test.ts',
    ]);
  });

  it('picks nothing for a file no script test reads', () => {
    expect(scriptTestsFor(['engine/src/core/error.cpp'], tests)).toEqual([]);
  });
});

describe('narrowToFiles', () => {
  const ids = (files: string[]) =>
    narrowToFiles(
      GATE_STEPS.filter((s) => s.scope === 'always'),
      files,
      tests,
    ).map((s) => s.argv.join(' '));

  it('formats only the given C/C++ files and runs only the script tests that read them', () => {
    expect(ids(['engine/src/core/error.cpp', 'scripts/lib/pool.ts', 'README.md'])).toEqual([
      'bun run scripts/format.ts --check engine/src/core/error.cpp',
      'bunx --no-install biome check .',
      'bun run scripts/lint/index.ts',
      'bun test scripts/lib/pool.test.ts',
    ]);
  });

  it('drops the format and script-test steps when nothing given is theirs', () => {
    expect(ids(['README.md'])).toEqual([
      'bunx --no-install biome check .',
      'bun run scripts/lint/index.ts',
    ]);
  });
});
