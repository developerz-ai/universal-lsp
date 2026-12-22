import { describe, expect, it } from 'bun:test';

import {
  BuildGraphError,
  buildGraph,
  defaultOutputs,
  objectsOf,
  sourcesOf,
  targetOf,
} from './build-graph.ts';

/** What CMake writes, on Linux: a library, two suites, and a name for each. */
const NINJA = `include CMakeFiles/rules.ninja
build engine/CMakeFiles/e.dir/src/a.cpp.o: CXX_COMPILER__e_Debug /s/engine/src/a.cpp | cmake_pch.hxx.pch || gen
  DEP_FILE = a.d
build engine/libe.a: CXX_STATIC_LIBRARY_LINKER__e_Debug engine/CMakeFiles/e.dir/src/a.cpp.o third/x.c.o
build tests/CMakeFiles/a_test.dir/a_test.cpp.o: CXX_COMPILER__a_test_Debug /s/tests/a_test.cpp
build tests/a_test tests/a_test[1]_tests.cmake | \${cmake_ninja_workdir}tests/a_test[1]_tests.cmake: $
  CXX_EXECUTABLE_LINKER__a_test_Debug tests/CMakeFiles/a_test.dir/a_test.cpp.o | engine/libe.a || gen
build tests/b_test: CXX_EXECUTABLE_LINKER__b_test_Debug tests/b$ b_test.cpp.o
build a_test: phony tests/a_test
build extra: phony tests/not_in_all
build tests/all: phony tests/a_test tests/b_test
build all: phony engine/libe.a tests/all
default all
`;

describe('what a build tree makes, and from what', () => {
  const graph = buildGraph(NINJA);

  it('makes everything `all` names, through the names of names', () => {
    expect(defaultOutputs(graph)).toEqual(['engine/libe.a', 'tests/a_test', 'tests/b_test']);
  });

  it('follows a binary to every C++ object it is made from, and to their sources', () => {
    const a = ['engine/CMakeFiles/e.dir/src/a.cpp.o', 'tests/CMakeFiles/a_test.dir/a_test.cpp.o'];
    expect([...objectsOf(graph, 'tests/a_test')].sort()).toEqual(a);
    expect(sourcesOf(graph, 'tests/a_test').sort()).toEqual([
      '/s/engine/src/a.cpp',
      '/s/tests/a_test.cpp',
    ]);
    expect([...objectsOf(graph, 'tests/b_test')]).toEqual(['tests/b b_test.cpp.o']);
  });

  it('reads what CMake writes on Windows', () => {
    const windows = buildGraph(
      [
        'build tests\\CMakeFiles\\a_test.dir\\a_test.cpp.obj: CXX D$:\\s\\tests\\a_test.cpp',
        'build tests\\a_test.exe tests\\a_test.pdb: LINK tests\\CMakeFiles\\a_test.dir\\a_test.cpp.obj',
        'build all: phony tests\\a_test.exe',
        '',
      ].join('\r\n'),
    );
    expect(defaultOutputs(windows)).toEqual(['tests/a_test.exe']);
    expect(targetOf('tests/a_test.exe')).toBe('a_test');
    expect(sourcesOf(windows, 'tests/a_test.exe')).toEqual(['D:/s/tests/a_test.cpp']);
  });

  it('refuses a file that is no build tree', () => {
    expect(() => buildGraph('')).toThrow(BuildGraphError);
  });
});
