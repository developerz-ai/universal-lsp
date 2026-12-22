import { describe, expect, it } from 'bun:test';

import { GATE_STEPS } from './gate.ts';
import { narrowToFiles, repoPaths, scriptTestsFor } from './narrow.ts';

describe('repoPaths', () => {
  it('reads paths as the caller typed them: ./x, from a subdirectory, or absolute', () => {
    expect(repoPaths(['./engine/src/a.cpp'], '/repo', '/repo')).toEqual(['engine/src/a.cpp']);
    expect(repoPaths(['b.cpp', '/repo/docs/x.md'], '/repo', '/repo/engine/src')).toEqual([
      'engine/src/b.cpp',
      'docs/x.md',
    ]);
  });

  it('refuses a path outside the checkout, naming it', () => {
    expect(() => repoPaths(['../other/x.cpp'], '/repo', '/repo')).toThrow(/outside .*\/repo/);
  });
});

const tests = new Map([
  ['scripts/lib/pool.test.ts', "import { runPool } from './pool.ts';"],
  ['scripts/ci-parity.test.ts', 'Bun.file(".github/workflows/perf.yml")'],
  ['scripts/qa/triage.test.ts', 'readdirSync(TRIAGE_DIR)'],
  ['scripts/dz-cutover.test.ts', "const DOC = 'docs/engine/dz-cutover.md';"],
]);

it('hands a workflow to biome, which formats its YAML', () => {
  const steps = narrowToFiles(GATE_STEPS, ['.github/workflows/ci.yml'], new Map(), '');
  expect(steps.find(({ id }) => id === 'ts-lint')?.argv).toContain('.github/workflows/ci.yml');
});

describe('scriptTestsFor', () => {
  it('picks a given test, the sibling test of a given script, and tests that name a given file', () => {
    expect(
      scriptTestsFor(
        ['scripts/lib/pool.ts', 'scripts/dz-cutover.test.ts', '.github/workflows/perf.yml'],
        tests,
      ),
    ).toEqual([
      'scripts/ci-parity.test.ts',
      'scripts/dz-cutover.test.ts',
      'scripts/lib/pool.test.ts',
    ]);
  });

  it('checks the SCIP baseline through its indirect path dependency', () => {
    expect(scriptTestsFor(['tests/corpus/scip/baseline.json'], new Map())).toEqual([
      'scripts/qa/scip.test.ts',
    ]);
  });

  it('picks CI parity for workflows discovered by glob', () => {
    expect(scriptTestsFor(['.github/workflows/new.yml'], tests)).toEqual([
      'scripts/ci-parity.test.ts',
    ]);
  });

  it('picks the cutover guard for a path named by the contract', () => {
    const contract = '## Contract\n| 1 | `tests/engine/cli/serve_smoke_test.cpp::Smoke.Parents` |';
    expect(scriptTestsFor(['tests/engine/cli/serve_smoke_test.cpp'], tests, contract)).toEqual([
      'scripts/dz-cutover.test.ts',
    ]);
  });

  it('picks nothing for a file no script test reads', () => {
    expect(scriptTestsFor(['engine/src/core/error.cpp'], tests)).toEqual([]);
  });
});

describe('narrowToFiles', () => {
  const ids = (files: string[]) =>
    narrowToFiles(GATE_STEPS, files, tests, '').map((s) => s.argv.join(' '));

  it('formats only the given C/C++ files and runs only the script tests that read them', () => {
    expect(ids(['engine/src/core/error.cpp', 'scripts/lib/pool.ts', 'README.md'])).toEqual([
      'bun install --frozen-lockfile',
      'bun run scripts/format.ts --check engine/src/core/error.cpp',
      'bunx --no-install biome check --no-errors-on-unmatched scripts/lib/pool.ts README.md',
      'bun run scripts/lint/index.ts',
      'bun run scripts/script-tests.ts scripts/lib/pool.test.ts --parallel=4 --timeout 60000',
      'bun run scripts/script-test-budget.ts',
    ]);
  });

  it('formats the tree when the formatter configuration changes', () => {
    expect(ids(['.clang-format', 'engine/src/core/error.cpp'])).toContain(
      'bun run scripts/format.ts --check',
    );
  });

  it('runs the triage tests for each differential report', () => {
    expect(ids(['tests/qa/differential/universal-lsp.json'])).toContain(
      'bun run scripts/script-tests.ts scripts/qa/triage.test.ts --parallel=4 --timeout 60000',
    );
  });

  it('lints every script when the linter configuration changes', () => {
    expect(ids(['biome.json'])).toContain('bunx --no-install biome check .');
  });

  it('checks markdown with biome, which formats its tables', () => {
    expect(ids(['CLAUDE.md'])).toContain(
      'bunx --no-install biome check --no-errors-on-unmatched CLAUDE.md',
    );
  });

  it('drops the format, lint, script-test and script-budget steps when nothing given is theirs', () => {
    expect(ids(['LICENSE'])).toEqual([
      'bun install --frozen-lockfile',
      'bun run scripts/lint/index.ts',
    ]);
  });
});
