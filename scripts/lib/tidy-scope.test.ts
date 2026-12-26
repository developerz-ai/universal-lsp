import { describe, expect, it } from 'bun:test';

import { computeAffected, UNKNOWN_BASE } from './affected.ts';
import { REPO_ROOT, trackedFiles } from './git.ts';
import { importClosure, relativeImports } from './script-imports.ts';
import {
  enforcedChecks,
  lintSources,
  NARROW_SOURCES,
  parseTidyArgs,
  parseTidyCosts,
  planShards,
  reachOf,
  runCosts,
  shardFiles,
  TIDY_DRIVER,
  TidyUsageError,
  tidyScope,
} from './tidy-scope.ts';

/** A small tree shaped like the real one. Paths only: the scope never reads a file. */
const TREE = [
  'graph-lite/include/graph-lite/graph-lite.h',
  'graph-lite/include/graph-lite.hpp',
  'graph-lite/include/graph-lite/handles.hpp',
  'graph-lite/src/store.hpp',
  'graph-lite/src/csr.hpp',
  'graph-lite/src/store.cpp',
  'graph-lite/src/csr.cpp',
  'graph-lite/src/abi.cpp',
  'engine/include/ulsp/core/arena.h',
  'engine/src/core/arena.cpp',
  'engine/src/text/detail.h',
  'engine/src/text/utf.cpp',
  'engine/src/text/lines.cpp',
  'analysis/src/registry.cpp',
  'daemon/src/main.cpp',
  'cli/src/main.cpp',
  // Linted, but owned by no subsystem in affected.ts.
  'tools/probe.cpp',
  'tests/engine/arena_test.cpp',
  'third_party/lua/lua.h',
];
const ALL = lintSources(TREE);
const scope = (changed: string[]) => tidyScope({ changed, files: TREE });
/** Everything linted under these subsystems, plus the file no subsystem owns. */
const under = (...subsystems: string[]) =>
  ALL.filter((file) => [...subsystems, 'tools'].some((s) => file.startsWith(`${s}/`)));
const ENGINE_REACH = under('engine', 'analysis', 'daemon', 'cli');

describe('lintSources', () => {
  it('is the C++ the project owns: no tests, nothing vendored', () => {
    expect(ALL).toContain('engine/src/core/arena.cpp');
    expect(ALL).toContain('engine/include/ulsp/core/arena.h');
    expect(ALL).not.toContain('tests/engine/arena_test.cpp');
    expect(ALL).not.toContain('third_party/lua/lua.h');
    expect(ALL).toEqual([...ALL].sort());
  });

  it('skips graph-lite.hpp fragments: they #error alone and lint through graph-lite.hpp', () => {
    expect(ALL).toContain('graph-lite/include/graph-lite.hpp');
    expect(ALL).toContain('graph-lite/include/graph-lite/graph-lite.h');
    expect(ALL).not.toContain('graph-lite/include/graph-lite/handles.hpp');
  });
});

describe('tidyScope', () => {
  it('selects nothing for a docs-only change', () => {
    const s = scope(['docs/spec.md', 'README.md']);
    expect(s.full).toBe(false);
    expect(s.files).toEqual([]);
  });

  it('selects a changed translation unit and nothing else', () => {
    expect(scope(['engine/src/core/arena.cpp']).files).toEqual(['engine/src/core/arena.cpp']);
  });

  it('widens a private header to its subsystem and every dependent one', () => {
    // Dependencies flow one way, so graph-lite stays out of an engine header's reach.
    const s = scope(['engine/src/text/detail.h']);
    expect(s.full).toBe(false);
    // Spelled out: a helper that mirrors the selector would agree with its bugs.
    expect(s.files).toEqual([
      'analysis/src/registry.cpp',
      'cli/src/main.cpp',
      'daemon/src/main.cpp',
      'engine/include/ulsp/core/arena.h',
      'engine/src/core/arena.cpp',
      'engine/src/text/detail.h',
      'engine/src/text/lines.cpp',
      'engine/src/text/utf.cpp',
      'tools/probe.cpp',
    ]);
    expect(s.reason).toContain('widened to engine, analysis, daemon, cli');

    const store = scope(['graph-lite/src/store.hpp']).files;
    expect(store).toEqual(ALL);
    // The header itself and its sibling are linted as main files, not just the TUs.
    expect(store).toContain('graph-lite/src/store.hpp');
    expect(store).toContain('graph-lite/src/csr.hpp');
  });

  it('keeps a linted file no subsystem owns whenever a subsystem widens', () => {
    // tools/probe.cpp may include any header; no dependency edge says it cannot.
    expect(scope(['cli/src/args.hpp']).files).toEqual(['cli/src/main.cpp', 'tools/probe.cpp']);
    // A translation unit widens nothing, so it drags nothing along.
    expect(scope(['cli/src/main.cpp']).files).toEqual(['cli/src/main.cpp']);
  });

  it('widens a public header exactly as it widens a private one', () => {
    expect(scope(['engine/include/ulsp/core/arena.h']).files).toEqual(
      scope(['engine/src/text/detail.h']).files,
    );
    expect(scope(['graph-lite/include/graph-lite/graph-lite.h']).files).toEqual(ALL);
  });

  it.each([
    'engine/src/text/detail.h',
    'engine/src/text/detail.hpp',
    'engine/src/text/tables.inc',
    'engine/src/text/detail.ipp',
    // A test header is owned by the subsystem it tests.
    'tests/engine/fixtures.hpp',
  ])('never narrows a change to %s below its subsystem', (header) => {
    // No include scan decides who a header reaches, so no spelling of an include
    // can hide an includer: `__has_include/**/(H(store))`, `#define HAS
    // __has_include`, a name spliced with backslash + form feed or a bare CR —
    // whatever the files say, the selection is the same.
    expect(scope([header]).files).toEqual(ENGINE_REACH);
  });

  it('widens a deleted or newly added header the same way: the listing is not consulted', () => {
    // An added header can flip a `__has_include` branch in a file that never names it.
    expect(scope(['engine/src/text/added.hpp']).files).toEqual(ENGINE_REACH);
  });

  it.each(['tools/gen/table.h', 'include/shared.hpp', 'config.inc'])(
    'runs everything when %s, a header no subsystem owns, changes',
    (header) => {
      const s = scope(['engine/src/core/arena.cpp', header]);
      expect(s.full).toBe(true);
      expect(s.files).toEqual(ALL);
      expect(s.reason).toContain(header);
    },
  );

  it.each([
    'include/shared.inl',
    'tools/gen/rules.def',
    'config/tidy.yaml',
    'tools/CMakeLists.txt',
  ])('runs everything when %s, a non-C++-unit file no subsystem owns, changes', (path) => {
    // Any extension can be included or generate an include; fail closed.
    const s = scope(['engine/src/core/arena.cpp', path]);
    expect(s.full).toBe(true);
    expect(s.files).toEqual(ALL);
    expect(s.reason).toContain(path);
  });

  it.each(['docs/engine/x.ipp.md', 'docs/snippets/table.inl', 'NOTES.md', 'LICENSE', 'NOTICE'])(
    'exempts prose: %s widens nothing',
    (path) => {
      expect(scope(['engine/src/core/arena.cpp', path]).files).toEqual([
        'engine/src/core/arena.cpp',
      ]);
    },
  );

  it('lints nothing for a doc a suite reads: the build needs it, no compiler does', () => {
    expect(scope(['docs/engine/cli.md', 'docs/plugins/schema.md']).files).toEqual([]);
  });

  it('widens a non-C++ file inside a subsystem the same way', () => {
    // A subsystem CMakeLists.txt moves flags; an embedded query becomes a
    // generated header.
    expect(scope(['analysis/queries/lua.scm']).files).toEqual(under('analysis', 'daemon', 'cli'));
    expect(scope(['engine/CMakeLists.txt']).files).toEqual(
      scope(['engine/include/ulsp/core/arena.h']).files,
    );
  });

  it('never lints a test, even a changed one', () => {
    expect(scope(['tests/engine/arena_test.cpp']).files).toEqual([]);
  });

  it('runs everything when the base is unknown', () => {
    const s = scope([UNKNOWN_BASE]);
    expect(s.full).toBe(true);
    expect(s.files).toEqual(ALL);
    expect(s.reason).toContain(UNKNOWN_BASE);
  });

  it.each([
    '.clang-tidy',
    'CMakeLists.txt',
    'CMakePresets.json',
    'cmake/Warnings.cmake',
    'third_party/lua/lua.h',
    // The driver and what it imports: a change to the selection lints everything.
    'scripts/tidy.ts',
    'scripts/lib/tidy-scope.ts',
    'scripts/lib/affected.ts',
    'scripts/lib/prereqs.ts',
    // Installs the binary and invokes the driver.
    '.github/workflows/ci.yml',
    // Can preload any module into the driver's process.
    'bunfig.toml',
  ])('runs everything when %s changes', (path) => {
    const s = scope(['engine/src/core/arena.cpp', path]);
    expect(s.full).toBe(true);
    expect(s.files).toEqual(ALL);
    expect(s.reason).toContain(path);
  });

  it.each([
    'scripts/lint/index.ts',
    'scripts/lib/tidy-scope.test.ts',
    'scripts/ci-parity.test.ts',
    'scripts/vendor/sync.ts',
    'bin/check',
    '.github/workflows/micro.yml',
    '.github/dependabot.yml',
    '.claude/skills/check/SKILL.md',
    'package.json',
    'bun.lock',
    'biome.json',
    '.bun-version',
    // bench/code_only.ts linted all 1,353 sources for a page of the docs, 90 machine minutes.
    'bench/code_only.ts',
    'evals/tasks/rack.json',
    'packages/npm/ulsp/package.json',
    'docker/ci.Dockerfile',
    'assets/logo.svg',
    '.devcontainer/devcontainer.json',
    'llms.txt',
    'release-please-config.json',
  ])('selects nothing for %s: no clang-tidy process reads it', (path) => {
    // A full run over every source for a TypeScript-only change overran the
    // 45-minute job. Alone it lints nothing; beside a source it widens nothing.
    expect(scope([path])).toMatchObject({ full: false, files: [] });
    expect(scope(['engine/src/core/arena.cpp', path]).files).toEqual(['engine/src/core/arena.cpp']);
  });

  it.each(['.clang-format', '.gitignore', 'tools/gen.py', 'scripts.cmake'])(
    'still runs everything for %s: a path nobody classified is not inert',
    (path) => {
      expect(scope([path])).toMatchObject({ full: true, files: ALL });
    },
  );

  it('lists every tracked file that runs everything, so a new folder is classified, not linted for', async () => {
    const tree = await trackedFiles();
    const top = (path: string) => path.replace(/^(cmake|tests\/support)\/.*/, '$1/');
    const all = tree.filter((path) => tidyScope({ changed: [path], files: [path] }).full);
    const driver = new Set([...TIDY_DRIVER, '.github/workflows/ci.yml']);
    expect([...new Set(all.filter((path) => !driver.has(path)).map(top))].sort()).toEqual([
      // What clang-tidy or the build reads, whatever it lints.
      '.clang-format',
      '.clang-tidy',
      '.gitattributes',
      '.gitignore',
      'CMakeLists.txt',
      'CMakePresets.json',
      'bunfig.toml',
      'cmake/',
      // Of no one subsystem, and it is code.
      'tests/CMakeLists.txt',
      'tests/support/',
      'third_party/manifest.json',
    ]);
  });

  it('calls no folder inert that holds a header or a file of the build', async () => {
    const read = /\.(?:h|hpp|inc|inl|def|ipp|cmake)$|(?:^|\/)CMakeLists\.txt$/;
    const inert = (await trackedFiles()).filter((path) => {
      const { full, files } = tidyScope({ changed: [path], files: [path] });
      return read.test(path) && !full && files.length === 0;
    });
    expect(inert.filter((path) => computeAffected([path]).subsystems.length === 0)).toEqual([]);
  });

  it('lists the driver as exactly scripts/tidy.ts and its imports', async () => {
    // An import added to the driver is code that decides what gets linted.
    expect(await importClosure(REPO_ROOT, ['scripts/tidy.ts'])).toEqual([...TIDY_DRIVER].sort());
  });

  it('finds every form of import when it walks the driver', () => {
    // A text search for `from '…'` misses a side-effect import: a module the
    // driver runs, exempt from the list.
    const source = [
      "import './side-effect.ts';",
      "import { a } from './named.ts';",
      "import type { T } from './type-only.ts';",
      "export { b } from './re-export.ts';",
      "const c = await import('./dynamic.ts');",
      "import { existsSync } from 'node:fs';",
      'console.log(a, b, c, existsSync);',
    ].join('\n');
    expect(relativeImports(source).sort()).toEqual([
      './dynamic.ts',
      './named.ts',
      './re-export.ts',
      './side-effect.ts',
    ]);
  });
});

describe('shards', () => {
  /** `n` files of `secs` each: every one measured. */
  const flat = (n: number, secs = 10) => {
    const files = Array.from({ length: n }, (_, i) => `engine/src/f${i}.cpp`);
    return { files, costs: Object.fromEntries(files.map((f) => [f, secs])) };
  };
  const split = (files: string[], costs: Record<string, number>) =>
    planShards(files, costs, 6).map((spec) => {
      const { shard } = parseTidyArgs(['--all', '--shard', spec], 8);
      return shardFiles(files, shard as NonNullable<typeof shard>, costs);
    });

  it('plans by measured cost: no job for nothing, one per budget, no more than there is room for', () => {
    expect(planShards([], flat(1).costs, 6)).toEqual([]);
    expect(planShards(flat(1).files, flat(1).costs, 6)).toEqual(['1/1']);
    // 130 x 10 s is exactly one budget; one more file needs a second shard.
    expect(planShards(flat(130).files, flat(130).costs, 6)).toHaveLength(1);
    expect(planShards(flat(131).files, flat(131).costs, 6)).toEqual(['1/2', '2/2']);
    expect(planShards(flat(5000).files, flat(5000).costs, 6)).toHaveLength(6);
    expect(planShards(flat(5000).files, flat(5000).costs, 8)).toHaveLength(8);
    // Never more jobs than files, however slow each one is.
    expect(planShards(flat(3, 5000).files, flat(3, 5000).costs, 6)).toEqual(['1/3', '2/3', '3/3']);
  });

  it('an unmeasured file costs the median measured one', () => {
    const { costs } = flat(5, 500);
    const fresh = Array.from({ length: 4 }, (_, i) => `engine/src/new${i}.cpp`);
    // Four unmeasured files at the 500 s median are two budgets, not four seconds.
    expect(planShards(fresh, costs, 6)).toEqual(['1/2', '2/2']);
  });

  it('deals every file into exactly one shard, whatever order they arrive in', () => {
    const { files, costs } = flat(462);
    const shards = split(files, costs);
    expect(shards).toHaveLength(4);
    expect(shards.flat().sort()).toEqual([...files].sort());
    expect(shards.map((s) => s.length)).toEqual([116, 116, 115, 115]);
    const spec = { index: 2, count: 4 };
    expect(shardFiles([...files].reverse(), spec, costs)).toEqual(shards[1] as string[]);
  });

  it('balances by cost, not by file count', () => {
    // One 450 s file and sixty 10 s ones, over two shards. Dealt by count, the
    // heavy file's shard would carry thirty light ones too: 750 s against 300.
    const { files, costs } = flat(60);
    const heavy = 'engine/src/lsp/assist.cpp';
    const all = [...files, heavy];
    const weights: Record<string, number> = { ...costs, [heavy]: 450 };
    const load = (shard: string[]) => shard.reduce((sum, f) => sum + (weights[f] as number), 0);
    const two = [1, 2].map((index) => shardFiles(all, { index, count: 2 }, weights));
    expect(two.map(load).sort()).toEqual([520, 530]);
    expect(two.flat().sort()).toEqual([...all].sort());
  });

  it('every planned shard is non-empty, from the real cost table', async () => {
    const costs = parseTidyCosts(
      await Bun.file(`${REPO_ROOT}/scripts/lib/tidy-costs.json`).json(),
      'tidy-costs.json',
    );
    for (const count of [1, 121, 462]) {
      const { files } = flat(count);
      for (const shard of split(files, costs)) expect(shard.length).toBeGreaterThan(0);
    }
    const files = Object.keys(costs);
    const shards = split(files, costs);
    expect(shards.flat().sort()).toEqual([...files].sort());
  });
});

describe('parseTidyArgs', () => {
  it('defaults to the changed files and every core', () => {
    expect(parseTidyArgs([], 8)).toEqual({ mode: '--changed', jobs: 8, plan: false, extra: [] });
    // `bin/dev tidy -j 2`: a job count alone must not lose the default scope.
    expect(parseTidyArgs(['-j', '2'], 8)).toEqual({
      mode: '--changed',
      jobs: 2,
      plan: false,
      extra: [],
    });
  });

  it('splits its own flags from clang-tidy arguments at --', () => {
    expect(parseTidyArgs(['--all', '-j', '3', '--', '--extra-arg=-v', '--all'], 8)).toEqual({
      mode: '--all',
      jobs: 3,
      plan: false,
      extra: ['--extra-arg=-v', '--all'],
    });
  });

  it('takes one slice of the selection, or plans the slices', () => {
    expect(parseTidyArgs(['--all', '--shard', '2/4'], 8)).toMatchObject({
      mode: '--all',
      shard: { index: 2, count: 4 },
      plan: false,
    });
    expect(parseTidyArgs(['--plan'], 8)).toMatchObject({ mode: '--changed', plan: true });
  });

  it.each([
    [['--all', '--changed']],
    [['-j']],
    [['-j', '0']],
    [['-j', 'many']],
    [['--everything']],
    [['--shard']],
    [['--shard', '0/4']],
    [['--shard', '5/4']],
    [['--shard', '2']],
    [['--shard', '1/4x']],
    [['--plan', '--shard', '1/4']],
    // What CI passes if its scope expression ever evaluates to nothing.
    [['']],
  ])('rejects %p', (argv) => {
    expect(() => parseTidyArgs(argv, 8)).toThrow(TidyUsageError);
  });

  it.each([
    '--fix',
    '-fix',
    '--fix-errors',
    '--fix-notes',
    '--export-fixes=fixes.yaml',
    '-export-fixes',
    // A response file can carry any of the above past this check.
    '@args.rsp',
  ])('rejects %s: every worker could write the same files', (flag) => {
    expect(() => parseTidyArgs(['--all', '--', flag], 8)).toThrow(TidyUsageError);
  });
});

describe('how much of the C++ a push has to compile', () => {
  it('is wide past a few dozen sources, whatever headers lost their verdict', () => {
    const files = (count: number, ext: string) =>
      Array.from({ length: count }, (_, i) => `engine/src/f${i}.${ext}`);
    expect(reachOf([])).toBe('narrow');
    expect(reachOf([...files(NARROW_SOURCES, 'cpp'), ...files(300, 'hpp')])).toBe('narrow');
    expect(reachOf(files(NARROW_SOURCES + 1, 'cpp'))).toBe('wide');
  });
});

describe('the run the cache shortens', () => {
  const files = Array.from({ length: 400 }, (_, i) => `engine/src/f${i}.cpp`);
  const costs = Object.fromEntries(files.map((file) => [file, 20]));

  it('plans for the files that will be linted, not for those that are replayed', () => {
    expect(planShards(files, runCosts(files, costs, undefined), 6)).toHaveLength(6);
    expect(planShards(files, runCosts(files, costs, []), 6)).toEqual(['1/1']);
    expect(planShards(files, runCosts(files, costs, files.slice(0, 80)), 6)).toHaveLength(2);
    // Not measured and to be linted: the median of the table, whatever is replayed.
    const added = [...files, 'engine/src/new.cpp'];
    expect(runCosts(added, costs, ['engine/src/new.cpp'])['engine/src/new.cpp']).toBe(20);
  });

  it('deals every file into exactly one shard for one list, the replayed ones included', () => {
    const weights = runCosts(files, costs, files.slice(0, 101));
    const specs = planShards(files, weights, 6);
    const shards = specs.map((_, i) =>
      shardFiles(files, { index: i + 1, count: specs.length }, weights),
    );
    expect(shards.flat().sort()).toEqual([...files].sort());
    const linted = shards.map((s) => s.filter((f) => files.indexOf(f) < 101).length);
    expect(Math.max(...linted) - Math.min(...linted)).toBeLessThanOrEqual(1);
  });
});

describe('enforcedChecks', () => {
  it('drops exactly the groups of .clang-tidy whose findings fail nothing', async () => {
    const config = await Bun.file(`${REPO_ROOT}/.clang-tidy`).text();
    expect(enforcedChecks(config)).toBe(
      '--checks=-cert-*,-cppcoreguidelines-*,-misc-*,-modernize-*,-portability-*',
    );
  });

  it('refuses a configuration it cannot read, rather than dropping an enforced check', () => {
    const config = (checks: string, errors: string) =>
      `Checks: >\n  -*,\n  ${checks}\n\nWarningsAsErrors: "${errors}"\n`;
    expect(enforcedChecks(config('bugprone-*, misc-*', 'bugprone-*'))).toBe('--checks=-misc-*');
    for (const [checks, errors] of [
      ['bugprone-*, misc-const-correctness', 'bugprone-*'],
      ['bugprone-*', 'misc-unused-parameters'],
      ['bugprone-*', 'performance-*'],
      ['bugprone-*', ''],
    ] as const)
      expect(() => enforcedChecks(config(checks, errors))).toThrow(TidyUsageError);
  });
});
