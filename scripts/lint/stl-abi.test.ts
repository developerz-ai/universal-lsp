import { describe, expect, it, setDefaultTimeout } from 'bun:test';

import { run as command } from '../lib/cmd.ts';
import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { run } from './stl-abi.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

const HOME = `# _ITERATOR_DEBUG_LEVEL is only named here
function(ulsp_stl_abi target abi)
    target_compile_definitions(\${target} PUBLIC _ITERATOR_DEBUG_LEVEL=0)
endfunction()
`;

async function flagged(files: Record<string, string>) {
  const fx = await fixture(files);
  const found = await run(fx.root, Object.keys(files));
  fx.dispose();
  return found.map(({ file, line }) => `${file}:${line}`);
}

describe('stl-abi', () => {
  it('flags a definition outside the function that names the ABI', async () => {
    expect(
      await flagged({
        'tests/CMakeLists.txt': `${HOME}add_compile_definitions(_GLIBCXX_USE_CXX11_ABI=0)\n`,
        'tests/graph-lite/CMakeLists.txt':
          'target_compile_definitions(a PUBLIC _ITERATOR_DEBUG_LEVEL=0)\n',
        'cmake/Warnings.cmake': 'if(x)\n  add_definitions(-D_GLIBCXX_DEBUG)\nendif()\n',
        'CMakePresets.json': '{\n"CMAKE_CXX_FLAGS": "-D_HAS_ITERATOR_DEBUGGING=0"\n}\n',
        'tests/a_test.cpp': '#include <vector>\n#  define _LIBCPP_ABI_BOUNDED_ITERATORS\n',
      }),
    ).toEqual([
      'tests/CMakeLists.txt:5',
      'tests/graph-lite/CMakeLists.txt:1',
      'cmake/Warnings.cmake:2',
      'CMakePresets.json:2',
      'tests/a_test.cpp:2',
    ]);
  });

  it('passes the function itself, a check of the value, and what others wrote', async () => {
    expect(
      await flagged({
        'tests/CMakeLists.txt': HOME,
        'tests/probe.hpp':
          'static_assert(_ITERATOR_DEBUG_LEVEL == 0);\n#define _GLIBCXX_DEBUGGER\n',
        'third_party/x/CMakeLists.txt': 'add_definitions(-D_GLIBCXX_DEBUG)\n',
      }),
    ).toEqual([]);
  });

  it('holds here', async () => {
    expect(await run()).toEqual([]);
  });
});

/** The functions as they are in tests/CMakeLists.txt, in a project with one suite. */
async function generated(suite: string, releaseStl: boolean) {
  const text = await Bun.file(`${REPO_ROOT}/tests/CMakeLists.txt`).text();
  const functions = ['ulsp_stl_abi', 'ulsp_test_objects'].map((name) => {
    const found = new RegExp(`^function\\(${name}\\b[\\s\\S]*?^endfunction\\(\\)`, 'm').exec(text);
    if (found === null) throw new Error(`tests/CMakeLists.txt has no function ${name}`);
    return found[0];
  });
  const fx = await fixture({
    'CMakeLists.txt': `cmake_minimum_required(VERSION 3.24)
project(suites CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(ULSP_ALLOC_PROBE_RELEASE_STL ${releaseStl ? 'ON' : 'OFF'})
${functions.join('\n')}
foreach(name GTest::gtest GTest::gtest_main headers ulsp_warnings ulsp_sanitizers)
    add_library(\${name} INTERFACE IMPORTED)
endforeach()
add_library(probe_gtest ${releaseStl ? 'STATIC a.cpp' : 'INTERFACE'})
ulsp_stl_abi(probe_gtest release)
add_library(unnamed STATIC a.cpp)
add_library(internal STATIC a.cpp)
ulsp_stl_abi(internal release)
function(suite gtest_main)
    add_executable(a_test a.cpp)
    ulsp_test_objects(objects \${gtest_main} \${ARGN})
    target_link_libraries(a_test PRIVATE \${ARGN} \${gtest_main} \${objects})
endfunction()
${suite}
`,
    'a.cpp': '',
    'tests/support/steps.cpp': '',
    'tests/support/waits.cpp': '',
    'tests/support/test_record.cpp': '',
  });
  const cmake = await command(['cmake', '-S', '.', '-B', 'b', '-G', 'Ninja'], fx.root);
  const database = Bun.file(`${fx.root}/b/compile_commands.json`);
  const commands: { file: string; command: string }[] = (await database.exists())
    ? await database.json()
    : [];
  fx.dispose();
  const release = commands
    .filter(({ command }) => command.includes('-D_ITERATOR_DEBUG_LEVEL=0'))
    .map(({ command }) => /CMakeFiles\/(\w+)\.dir/.exec(command)?.[1]);
  return { code: cmake.code, stderr: cmake.stderr.replace(/\s+/g, ' '), release: new Set(release) };
}

describe('what a suite is linked from', () => {
  it('is compiled for the STL of its gtest, the record of its tests included', async () => {
    const windows = await generated('suite(probe_gtest internal headers)', true);
    expect(windows).toMatchObject({ code: 0, stderr: '' });
    expect([...windows.release].sort()).toEqual([
      'a_test',
      'internal',
      'probe_gtest',
      'ulsp_test_record_release',
      'ulsp_test_support_release',
    ]);
    const usual = await generated('suite(GTest::gtest_main unnamed)', true);
    expect(usual).toMatchObject({ code: 0, stderr: '' });
    expect([...usual.release].sort()).toEqual(['internal', 'probe_gtest']);
    expect((await generated('suite(probe_gtest internal)', false)).release.size).toBe(0);
  });

  it('is refused on every system when two parts of it differ', async () => {
    for (const [suite, why] of [
      ['suite(GTest::gtest_main internal)', 'ULSP_STL_ABI'],
      ['suite(probe_gtest unnamed)', "'release' STL ABI, and links unnamed, which says none"],
      [
        'suite(probe_gtest internal)\nulsp_test_objects(other GTest::gtest_main)\n' +
          'target_link_libraries(a_test PRIVATE ulsp_test_record_default)',
        'ULSP_STL_ABI',
      ],
    ] as const) {
      const { code, stderr } = await generated(suite, false);
      expect({ suite, code }).toEqual({ suite, code: 1 });
      expect(stderr).toContain(why);
    }
  });
});
