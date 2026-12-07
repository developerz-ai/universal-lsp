import { describe, expect, it } from 'bun:test';

import { UNKNOWN_BASE } from './affected.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { lintSources, parseIncludes, tidyArgv, tidyScope } from './tidy-scope.ts';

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
      '// #include "commented.h"',
      'const char* s = "#include \\"string.h\\"";',
      '#include MACRO_NAME',
    ].join('\r\n');
    expect(parseIncludes(text)).toEqual(['a/b.h', 'c/d.hpp', 'e.h']);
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
