import { describe, expect, it } from 'bun:test';

import { run } from './lib/cmd.ts';
import { REPO_ROOT, trackedFiles } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';
import { expectWholeThrows } from './lib/windows-throws.ts';
import { canConfigureWindows, configureWindows, must } from './lib/windows-tree.ts';

const NAMED = `${REPO_ROOT}/cmake/windows_pch_exceptions.hpp`;
const named = await Bun.file(NAMED).text();

/**
 * Why cmake/windows_pch_exceptions.hpp is read by every file with a precompiled header on
 * Windows. A `throw` for that target names the exception's copy constructor in a table, which
 * std::exception_ptr calls to copy it. From a precompiled header clang writes 0 there: 18 does,
 * and so do 22 and the one CI's cells have. Compiled for Windows here, by the flags
 * cmake/BuildSpeed.cmake gives there, as far as the object.
 */
describe.skipIf(!canConfigureWindows())(
  'an exception thrown in a precompiled header, on Windows',
  () => {
    /** Builds a library whose one file throws from its precompiled header; `types`: those named. */
    async function build(dir: string, types: string[]): Promise<string> {
      const files: Record<string, string> = {
        'CMakeLists.txt': `cmake_minimum_required(VERSION 3.24)
project(probe LANGUAGES C CXX)
include(cmake/BuildSpeed.cmake)
include_directories(include)
add_library(probe OBJECT use.cpp)
ulsp_precompile(probe error.hpp)
add_library(other OBJECT other.cpp)
target_precompile_headers(other REUSE_FROM probe)
`,
        'cmake/BuildSpeed.cmake': await Bun.file(`${REPO_ROOT}/cmake/BuildSpeed.cmake`).text(),
        'cmake/windows_pch_exceptions.hpp': [
          '#include <error.hpp>',
          /^#define ULSP_THROWN.*$/m.exec(named)?.[0],
          ...types.map((type) => `ULSP_THROWN(${type});`),
          '#undef ULSP_THROWN\n',
        ].join('\n'),
        'include/error.hpp': `#pragma once
namespace std { struct exception { exception(); exception(const exception&); void* p; }; }
namespace ulsp {
struct Error : std::exception { Error(); Error(const Error&); };
template <int Code> struct Coded : Error { Coded(); };
}
inline void fail() { throw ulsp::Error(); }
inline void coded() { throw ulsp::Coded<3>(); }
`,
        // What a file throws itself is right, copied by its bytes or not.
        'use.cpp': `namespace { struct Mine {}; }
void use(int i) { struct Local {}; if (i == 1) fail(); if (i == 2) throw Mine(); throw Local(); }
`,
        'other.cpp': 'void other() { coded(); }\n',
      };
      for (const [name, text] of Object.entries(files)) await Bun.write(`${dir}/${name}`, text);
      const tree = await configureWindows(dir, ['-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror']);
      await must(['cmake', '--build', tree]);
      return tree;
    }

    it('has no copy constructor yet, and the build says so', async () => {
      using scratch = scratchDir('ulsp-pch-exceptions-');
      const tree = await build(scratch.dir, []);
      // Once this builds, and Windows's clang is as new: remove the header and these tests.
      const problem = await expectWholeThrows(tree).then(String, String);
      expect(problem).toContain('  Error@ulsp@@ (CMakeFiles/');
      expect(problem).toContain('  ?$Coded@$02@ulsp@@ (CMakeFiles/other.dir/other.cpp.obj)');
      expect(problem).toContain('  exception@std@@ (CMakeFiles/');
      expect(problem).toEndWith('Fix: name each in cmake/windows_pch_exceptions.hpp');
      expect(problem).not.toMatch(/Mine|Local/);
      await expect(expectWholeThrows(`${scratch.dir}/include`)).rejects.toThrow('build it first');
    }, 60_000);

    it('has it once the type is named, its bases with it', async () => {
      using scratch = scratchDir('ulsp-pch-exceptions-');
      const tree = await build(scratch.dir, ['ulsp::Error']);
      const problem = await expectWholeThrows(tree).then(String, String);
      expect(problem).toContain('Coded');
      expect(problem).not.toContain('use.cpp');
      await build(scratch.dir, ['ulsp::Error', 'ulsp::Coded<3>']);
      expect(await expectWholeThrows(tree)).toBe(2);
    }, 60_000);
  },
);

it.skipIf(Bun.which('c++') === null)(
  'the types named for Windows are ones there are',
  async () => {
    // By this system's compiler and library, and twice, as a file reads it: in the precompiled
    // header and after it.
    const twice = ['-include', NAMED, '-include', NAMED];
    const include = ['engine', 'analysis', 'graph-lite'].map(
      (dir) => `-I${REPO_ROOT}/${dir}/include`,
    );
    const warnings = ['-Wall', '-Wextra', '-Wpedantic', '-Wshadow', '-Werror'];
    const flags = ['-std=c++20', '-fsyntax-only', ...warnings, ...include, ...twice];
    expect(await run(['c++', ...flags, '-x', 'c++', '/dev/null'])).toMatchObject({
      code: 0,
      stderr: '',
    });
  },
  60_000,
);

it('every type a public header throws is named for Windows', async () => {
  const missing: string[] = [];
  let throws = 0;
  for (const path of await trackedFiles([
    'engine/include',
    'analysis/include',
    'graph-lite/include',
  ])) {
    const text = await Bun.file(`${REPO_ROOT}/${path}`).text();
    for (const [, type = ''] of text.replace(/\/\/.*$/gm, '').matchAll(/\bthrow ([\w:]+)[({]/g)) {
      throws++;
      const name = type.split('::').at(-1);
      if (!new RegExp(`^ULSP_THROWN\\([\\w:]*\\b${name}\\);`, 'm').test(named))
        missing.push(`${path}: ${type}`);
    }
  }
  expect(throws).toBeGreaterThan(5);
  expect(missing).toEqual([]);
});
