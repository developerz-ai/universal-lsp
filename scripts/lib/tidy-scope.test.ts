import { describe, expect, it } from 'bun:test';

import { UNKNOWN_BASE } from './affected.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';
import {
  lintSources,
  parseIncludes,
  parseTidyArgs,
  TidyUsageError,
  tidyArgv,
  tidyScope,
  UNRESOLVED_INCLUDE,
} from './tidy-scope.ts';

/** A small tree shaped like the real one: file → the include strings it carries. */
const TREE: Record<string, string[]> = {
  'graph-lite/include/graph-lite/graph-lite.h': [],
  'graph-lite/src/store.hpp': ['graph-lite/graph-lite.h', 'vector'],
  'graph-lite/src/csr.hpp': ['store.hpp'],
  'graph-lite/src/store.cpp': ['store.hpp'],
  'graph-lite/src/csr.cpp': ['csr.hpp'],
  'graph-lite/src/abi.cpp': ['graph-lite/graph-lite.h'],
  'engine/include/ulsp/core/arena.h': ['cstddef'],
  'engine/src/core/arena.cpp': ['ulsp/core/arena.h'],
  'engine/src/text/detail.h': [],
  'engine/src/text/utf.cpp': ['detail.h'],
  'engine/src/text/lines.cpp': ['../text/detail.h'],
  'analysis/src/registry.cpp': ['ulsp/core/arena.h'],
  'tests/engine/arena_test.cpp': ['ulsp/core/arena.h', 'gtest/gtest.h'],
  'third_party/lua/lua.h': [],
};
const ALL = lintSources(Object.keys(TREE));
const scope = (changed: string[]) => tidyScope({ changed, includes: TREE });

describe('lintSources', () => {
  it('is the C++ the project owns: no tests, nothing vendored', () => {
    expect(ALL).toContain('engine/src/core/arena.cpp');
    expect(ALL).toContain('engine/include/ulsp/core/arena.h');
    expect(ALL).not.toContain('tests/engine/arena_test.cpp');
    expect(ALL).not.toContain('third_party/lua/lua.h');
    expect(ALL).toEqual([...ALL].sort());
  });
});

describe('parseIncludes', () => {
  it('reads quoted and angled includes, indented or spaced after the hash', () => {
    const text = [
      '#include "a/b.h"',
      '  #  include <c/d.hpp>',
      '#include\t"e.h" // trailing',
      '#import "f.h"',
      '// #include "commented.h"',
      'const char* s = "#include \\"string.h\\"";',
    ].join('\r\n');
    expect(parseIncludes(text)).toEqual(['a/b.h', 'c/d.hpp', 'e.h', 'f.h']);
  });

  it.each([
    '#include MACRO_NAME',
    '#include /* private */ "store.hpp"',
    '#  include\\\n"store.hpp"',
    '#include_next <stdlib.h>',
  ])('marks %p unresolved instead of dropping it', (line) => {
    // A directive the scan cannot read is an edge it cannot rule out.
    expect(parseIncludes(`#include "a.h"\n${line}\n`)).toEqual(['a.h', UNRESOLVED_INCLUDE]);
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

  it('follows a changed private header to its includers, transitively', () => {
    // store.hpp ← csr.hpp ← csr.cpp: the second hop is the one a one-level scan misses.
    expect(scope(['graph-lite/src/store.hpp']).files).toEqual([
      'graph-lite/src/csr.cpp',
      'graph-lite/src/csr.hpp',
      'graph-lite/src/store.cpp',
      'graph-lite/src/store.hpp',
    ]);
  });

  it('resolves an include relative to the including file', () => {
    expect(scope(['engine/src/text/detail.h']).files).toEqual([
      'engine/src/text/detail.h',
      'engine/src/text/lines.cpp',
      'engine/src/text/utf.cpp',
    ]);
  });

  it('follows a deleted header: its includers still name it', () => {
    const { 'engine/src/text/detail.h': _deleted, ...rest } = TREE;
    const s = tidyScope({ changed: ['engine/src/text/detail.h'], includes: rest });
    expect(s.files).toEqual(['engine/src/text/lines.cpp', 'engine/src/text/utf.cpp']);
  });

  it('keeps an includer whose directive the scan cannot read', () => {
    // Raw source through the parser: a pre-parsed table would hide the miss.
    const sources: Record<string, string> = {
      'graph-lite/src/store.hpp': '',
      'graph-lite/src/csr.cpp': '#include /* private */ "store.hpp"\n',
      'graph-lite/src/abi.cpp': '#define HDR "store.hpp"\n#include HDR\n',
      'graph-lite/src/other.cpp': '#include <vector>\n',
    };
    const includes = Object.fromEntries(
      Object.entries(sources).map(([file, text]) => [file, parseIncludes(text)]),
    );
    expect(tidyScope({ changed: ['graph-lite/src/store.hpp'], includes }).files).toEqual([
      'graph-lite/src/abi.cpp',
      'graph-lite/src/csr.cpp',
      'graph-lite/src/store.hpp',
    ]);
  });

  it('widens a public header to its subsystem and every dependent one', () => {
    // An include scan cannot see through a generated header or a macro, and a
    // public header is the one everything downstream reaches. Dependencies flow
    // one way, so graph-lite stays out of an engine header's reach.
    const s = scope(['engine/include/ulsp/core/arena.h']);
    expect(s.full).toBe(false);
    expect(s.files).toEqual(
      ALL.filter((f) => f.startsWith('engine/') || f.startsWith('analysis/')),
    );
    expect(scope(['graph-lite/include/graph-lite/graph-lite.h']).files).toEqual(ALL);
  });

  it('widens a non-C++ file inside a subsystem the same way', () => {
    // A subsystem CMakeLists.txt moves flags; an embedded query becomes a
    // generated header. Neither shows up in an include scan.
    expect(scope(['analysis/queries/lua.scm']).files).toEqual(['analysis/src/registry.cpp']);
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
  it('runs the pinned binary against the dev compile database', () => {
    expect(tidyArgv('engine/src/x.cpp', ['--extra-arg=-v'])).toEqual([
      PINNED_CLANG_TIDY,
      '-p',
      'build/dev',
      '--extra-arg=-v',
      'engine/src/x.cpp',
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
  ])('rejects %s: every worker would write the same files', (flag) => {
    expect(() => parseTidyArgs(['--all', '--', flag], 8)).toThrow(TidyUsageError);
  });
});
