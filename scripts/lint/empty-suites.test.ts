import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { noneOnWindows, run } from './empty-suites.ts';

const POSIX = '#if !defined(_WIN32)\nTEST(A, B) {}\n#endif\n';
const EVERYWHERE = 'TEST(A, B) {}\n';

const files = async (list: string, tests: Record<string, string>) => {
  const { root } = await fixture({
    'CMakeLists.txt': 'add_subdirectory(tests)\n',
    ...Object.fromEntries(Object.entries(tests).map(([file, text]) => [`tests/${file}`, text])),
    'tests/CMakeLists.txt': list,
  });
  return (await run(root)).map((finding) => finding.file);
};

describe('empty-suites', () => {
  it('flags a suite that has no test on Windows', async () => {
    const list = 'ulsp_add_test(one\n    SOURCES a_test.cpp fixture.cpp\n    LINK ulsp::index)\n';
    expect(await files(list, { 'a_test.cpp': POSIX, 'fixture.cpp': '' })).toEqual([
      'tests/a_test.cpp',
    ]);
    expect(await files(list, { 'a_test.cpp': EVERYWHERE, 'fixture.cpp': '' })).toEqual([]);
  });

  it('finds the test of a suite in whatever file it is', async () => {
    const list = 'ulsp_add_test(one SOURCES a_test.cpp fixture.cpp)\n';
    const other = 'TEST(C, D) {}\n';
    expect(await files(list, { 'a_test.cpp': POSIX, 'fixture.cpp': other })).toEqual([]);
  });

  it('leaves out a suite that is not registered on Windows', async () => {
    const add = 'ulsp_add_test(one SOURCES a_test.cpp)\n';
    const tests = { 'a_test.cpp': POSIX };
    for (const condition of [
      'NOT WIN32',
      'UNIX',
      'APPLE',
      'CMAKE_SYSTEM_NAME STREQUAL "Linux"',
      'NOT WIN32 AND BUILD_SHARED_LIBS',
    ])
      expect({
        condition,
        flagged: await files(`if(${condition})\n${add}endif()\n`, tests),
      }).toEqual({ condition, flagged: [] });
    for (const condition of ['WIN32', 'BUILD_SHARED_LIBS', 'NOT WIN32 OR X', 'NOT (WIN32 AND X)'])
      expect({
        condition,
        flagged: await files(`if(${condition})\n${add}endif()\n`, tests),
      }).toEqual({ condition, flagged: ['tests/a_test.cpp'] });
    const branches = (first: string) => `if(${first})\n  set(a 1)\nelseif(X)\n${add}endif()\n`;
    expect(await files(branches('WIN32'), tests)).toEqual([]);
    expect(await files(branches('APPLE'), tests)).toEqual(['tests/a_test.cpp']);
    expect(await files(`if(WIN32)\nelse()\n  if(X)\n${add}endif()\nendif()\n`, tests)).toEqual([]);
    expect(await files(`if(NOT WIN32)\nelse()\n${add}endif()\n`, tests)).toEqual([
      'tests/a_test.cpp',
    ]);
    expect(await files(`if(NOT WIN32)\nendif()\n${add}`, tests)).toEqual(['tests/a_test.cpp']);
    // Nor is what a whole directory of such a branch registers.
    const below = { 'x/CMakeLists.txt': add, 'x/a_test.cpp': POSIX };
    expect(await files('if(NOT WIN32)\n  add_subdirectory(x)\nendif()\n', below)).toEqual([]);
    expect(await files('add_subdirectory(x)\n', below)).toEqual(['tests/x/a_test.cpp']);
    // Two ways lead there, and one of them is Windows' own, whichever is followed first.
    const deep = { 'x/CMakeLists.txt': 'add_subdirectory(y)\n', 'x/y/CMakeLists.txt': add };
    for (const condition of ['WIN32', 'NOT WIN32']) {
      const list = `if(${condition})\n  add_subdirectory(x)\nelse()\n  add_subdirectory(x)\nendif()\n`;
      expect(await files(list, { ...deep, 'x/y/a_test.cpp': POSIX })).toEqual([
        'tests/x/y/a_test.cpp',
      ]);
    }
  });

  it('asks all files of one suite together', async () => {
    const list = 'ulsp_add_test(one SOURCES a_test.cpp b_test.cpp)\n';
    expect(await files(list, { 'a_test.cpp': POSIX, 'b_test.cpp': EVERYWHERE })).toEqual([]);
    expect(await files(list, { 'a_test.cpp': POSIX, 'b_test.cpp': POSIX })).toEqual([
      'tests/a_test.cpp',
    ]);
  });

  it('and those that are put to it later', async () => {
    const list =
      'ulsp_add_test(one SOURCES a_test.cpp)\nulsp_add_test(two SOURCES c_test.cpp)\n' +
      'target_sources(one PRIVATE b_test.cpp)\n';
    const tests = { 'a_test.cpp': POSIX, 'b_test.cpp': EVERYWHERE, 'c_test.cpp': POSIX };
    expect(await files(list, tests)).toEqual(['tests/c_test.cpp']);
    // Not where Windows does not come by.
    const elsewhere = list.replace(/target_sources.*/, 'if(NOT WIN32)\n  $&\nendif()');
    expect(await files(elsewhere, tests)).toEqual(['tests/a_test.cpp', 'tests/c_test.cpp']);
  });

  it('takes each word of a loop for a suite of its own', async () => {
    const list =
      // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
      'foreach(suite a b)\n    ulsp_add_test(x_${suite} SOURCES x_${suite}_test.cpp)\nendforeach()\n';
    const each = { 'x_a_test.cpp': EVERYWHERE, 'x_b_test.cpp': POSIX };
    expect(await files(list, each)).toEqual(['tests/x_b_test.cpp']);
    // With one more that both have: the tests of the first suite are none of the second one.
    const shared = list.replace('_test.cpp)', '_test.cpp all_test.cpp)');
    expect(await files(shared, { ...each, 'all_test.cpp': POSIX })).toEqual(['tests/x_b_test.cpp']);
  });

  it('gives each suite of a loop the files that do not go with its word, however many', async () => {
    const list =
      'set(files posix_test.cpp portable_test.cpp)\nforeach(suite a b)\n' +
      // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variables
      '    ulsp_add_test(x_${suite} SOURCES "${files}")\nendforeach()\n';
    const both = { 'posix_test.cpp': POSIX, 'portable_test.cpp': EVERYWHERE };
    expect(await files(list, both)).toEqual([]);
    expect(await files(list, { ...both, 'portable_test.cpp': POSIX })).toEqual([
      'tests/posix_test.cpp',
      'tests/posix_test.cpp',
    ]);
  });

  it('reads which branch a test stands in', () => {
    expect(noneOnWindows('#ifndef _WIN32\nTEST_F(A, B) {}\n#endif\n')).toBe(true);
    expect(noneOnWindows('#if !defined(_WIN32)\n#if X\nTEST(A, B) {}\n#endif\n#endif\n')).toBe(
      true,
    );
    expect(noneOnWindows('#if !defined(_WIN32)\n#else\nTEST(A, B) {}\n#endif\n')).toBe(false);
    expect(noneOnWindows('#if defined(_WIN32)\nTEST(A, B) {}\n#endif\n')).toBe(false);
    for (const windows of ['#ifdef _WIN32', '#if defined(_WIN32)', '#if defined(_WIN32) || X'])
      expect(noneOnWindows(`${windows}\n#else\nTEST(A, B) {}\n#endif\n`)).toBe(true);
    const elif = '#if !defined(_WIN32)\nTEST(A, B) {}\n#elif ';
    expect(noneOnWindows(`${elif}!defined(_WIN32)\nTEST(A, C) {}\n#endif\n`)).toBe(true);
    expect(noneOnWindows(`${elif}X\nTEST(A, C) {}\n#endif\n`)).toBe(false);
    expect(noneOnWindows('#if defined(_WIN32) && X\n#else\nTEST(A, B) {}\n#endif\n')).toBe(false);
    expect(noneOnWindows('#if !defined(_WIN32) || X\nTEST(A, B) {}\n#endif\n')).toBe(false);
    expect(noneOnWindows('#if defined(_WIN32) == 0\n#else\nTEST(A, B) {}\n#endif\n')).toBe(false);
    expect(noneOnWindows('#if !defined(_WIN32) == 0\nTEST(A, B) {}\n#endif\n')).toBe(false);
    expect(noneOnWindows('#if !defined(_WIN32) && X // no\nTEST(A, B) {}\n#endif\n')).toBe(true);
    for (const end of ['\\\n', '\\\r\n']) {
      const either = `#if !defined(_WIN32) && X ${end}  || Y\nTEST(A, B) {}\n#endif\n`;
      expect(noneOnWindows(either)).toBe(false);
      const below = `#if ${end}  !defined(_WIN32)\nTEST(A, B) {}\n#endif\n`;
      expect(noneOnWindows(below)).toBe(true);
    }
    expect(noneOnWindows(`#if !defined(_WIN32)\n#include <a>\n#endif\n${EVERYWHERE}`)).toBe(false);
    expect(noneOnWindows('int main() {}\n'), 'a file without a test is not asked').toBe(false);
  });
});
