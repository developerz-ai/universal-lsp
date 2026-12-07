import { describe, expect, it } from 'bun:test';

import { UNKNOWN_BASE } from './affected.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { lintSources, parseTidyArgs, TidyUsageError, tidyArgv, tidyScope } from './tidy-scope.ts';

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
    'scripts/tidy.ts',
    'scripts/lib/tidy-scope.ts',
    '.github/workflows/ci.yml',
  ])('runs everything when %s changes', (path) => {
    const s = scope(['engine/src/core/arena.cpp', path]);
    expect(s.full).toBe(true);
    expect(s.files).toEqual(ALL);
    expect(s.reason).toContain(path);
  });
});

describe('tidyArgv', () => {
  it.each(['@café.cpp', '-x.cpp'])('anchors %s so it is a file, not an argument', (file) => {
    expect(tidyArgv(file, ['--extra-arg=-v'])[3]).toBe(`./${file}`);
  });

  it('names the file before passthrough args, so a `--` among them cannot swallow it', () => {
    // `bin/dev tidy --all -- -- -std=c++20`: after clang-tidy's own `--`
    // everything is a compiler flag, the source path included.
    expect(tidyArgv('engine/src/x.cpp', ['--', '-std=c++20'])).toEqual([
      PINNED_CLANG_TIDY,
      '-p',
      'build/dev',
      'engine/src/x.cpp',
      '--',
      '-std=c++20',
    ]);
  });

  it('runs the pinned binary against the dev compile database', () => {
    expect(tidyArgv('engine/src/x.cpp', ['--extra-arg=-v'])).toEqual([
      PINNED_CLANG_TIDY,
      '-p',
      'build/dev',
      'engine/src/x.cpp',
      '--extra-arg=-v',
    ]);
  });
});

describe('parseTidyArgs', () => {
  it('defaults to the changed files and every core', () => {
    expect(parseTidyArgs([], 8)).toEqual({ mode: '--changed', jobs: 8, extra: [] });
    // `bin/dev tidy -j 2`: a job count alone must not lose the default scope.
    expect(parseTidyArgs(['-j', '2'], 8)).toEqual({ mode: '--changed', jobs: 2, extra: [] });
  });

  it('splits its own flags from clang-tidy arguments at --', () => {
    expect(parseTidyArgs(['--all', '-j', '3', '--', '--extra-arg=-v', '--all'], 8)).toEqual({
      mode: '--all',
      jobs: 3,
      extra: ['--extra-arg=-v', '--all'],
    });
  });

  it.each([
    [['--all', '--changed']],
    [['-j']],
    [['-j', '0']],
    [['-j', 'many']],
    [['--everything']],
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
