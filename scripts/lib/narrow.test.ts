import { describe, expect, it } from 'bun:test';
import { Glob } from 'bun';
import { GATE_STEPS } from './gate.ts';
import { REPO_ROOT } from './git.ts';
import { narrowToChange, narrowToFiles, READS_PRODUCT, scriptTestsFor } from './narrow.ts';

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
      'scripts/ci-portability.test.ts',
      'scripts/dz-cutover.test.ts',
      'scripts/lib/affected.test.ts',
      'scripts/lib/pool.test.ts',
      'scripts/lib/tidy-scope.test.ts',
    ]);
  });

  // Both were green here and red in the whole suite: neither test names the file it was red for.
  it('picks the tests that find a file themselves: by a grep of the tree, or as an import', async () => {
    const real = new Map<string, string>();
    for (const test of new Glob('scripts/**/*.test.ts').scanSync({ cwd: REPO_ROOT }))
      real.set(test, await Bun.file(`${REPO_ROOT}/${test}`).text());
    for (const file of ['docs/engine/releasing.md', 'engine/src/core/error.cpp', 'LICENSE'])
      expect(scriptTestsFor([file], real)).toContain('scripts/public-tree.test.ts');
    expect(scriptTestsFor(['scripts/ctest.ts'], real)).toContain('scripts/lib/affected.test.ts');
    expect(scriptTestsFor(['scripts/tidy.ts'], real)).toContain('scripts/lib/tidy-scope.test.ts');
    expect(scriptTestsFor(['scripts/perf/gate.ts'], real)).toContain(
      'scripts/perf/index_bench.test.ts',
    );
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
      'bun run scripts/script-tests.ts scripts/ci-portability.test.ts scripts/lib/affected.test.ts ' +
        'scripts/lib/pool.test.ts scripts/lib/tidy-scope.test.ts --parallel=4 --timeout 60000',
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

describe('narrowToChange', () => {
  const FAST = GATE_STEPS.filter(({ scope }) => scope !== 'full');
  const steps = (files: string[]) => narrowToChange(FAST, files, tests, '');
  const argv = (files: string[], id: string) => steps(files).find((s) => s.id === id)?.argv;
  const all = (id: string) => GATE_STEPS.find((s) => s.id === id)?.argv;

  it('formats and lints what changed, and still builds and tests', () => {
    const files = ['engine/src/core/error.cpp', 'docs/README.md'];
    expect(argv(files, 'format')).toEqual([...(all('format') ?? []), files[0] as string]);
    expect(argv(files, 'ts-lint')).toContain('docs/README.md');
    expect(argv(files, 'guards')).toEqual(all('guards'));
    for (const id of ['build', 'test', 'test-budget', 'standalone-build'])
      expect(argv(files, id)).toEqual(all(id));
  });

  it('gives biome no file the change deletes: it fails on one', () => {
    const gone = new Set(['scripts/lib/pool.ts']);
    const lint = narrowToChange(FAST, ['scripts/lib/pool.ts', 'README.md'], tests, '', gone).find(
      ({ id }) => id === 'ts-lint',
    );
    expect(lint?.argv.slice(-1)).toEqual(['README.md']);
    expect(lint?.argv).not.toContain('scripts/lib/pool.ts');
  });

  it('runs every script test unless the change is to the product alone', () => {
    const cpp = ['engine/src/core/error.cpp', 'plugins/python/plugin.lua'];
    expect(argv(cpp, 'script-tests')).toEqual([
      'bun',
      'run',
      'scripts/script-tests.ts',
      ...READS_PRODUCT,
      '--parallel=4',
      '--timeout',
      '60000',
    ]);
    expect(argv(cpp, 'script-test-budget')).toEqual(all('script-test-budget'));
    for (const other of ['scripts/lib/pool.ts', 'engine/CMakeLists.txt', 'docs/README.md'])
      expect(argv([...cpp, other], 'script-tests')).toEqual(all('script-tests'));
  });

  it('knows every script test that looks through the product', async () => {
    const looks =
      /'git',[^\]]{0,80}'grep'|\['grep', |\['ls-files', '-z'\]|Glob\('(?:tests|plugins)\/[^']*\.(?:cpp|lua)'\)|readdirSync\(`\$\{REPO_ROOT\}\/(?:plugins|engine|analysis|tests)\b/s;
    for (const file of READS_PRODUCT)
      expect({ file, there: await Bun.file(`${REPO_ROOT}/${file}`).exists() }).toEqual({
        file,
        there: true,
      });
    for await (const file of new Glob('scripts/**/*.test.ts').scan({ cwd: REPO_ROOT })) {
      if (file === 'scripts/lib/narrow.test.ts') continue;
      if (looks.test(await Bun.file(`${REPO_ROOT}/${file}`).text()))
        expect(READS_PRODUCT).toContain(file);
    }
  });
});
