import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { noneOnWindows, run } from './empty-suites.ts';

const POSIX = '#if !defined(_WIN32)\nTEST(A, B) {}\n#endif\n';
const EVERYWHERE = 'TEST(A, B) {}\n';

const files = async (list: string, tests: Record<string, string>) => {
  const { root } = await fixture({
    'CMakeLists.txt': 'add_subdirectory(tests)\n',
    'tests/CMakeLists.txt': list,
    ...Object.fromEntries(Object.entries(tests).map(([file, text]) => [`tests/${file}`, text])),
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
    expect(noneOnWindows(`#if !defined(_WIN32)\n#include <a>\n#endif\n${EVERYWHERE}`)).toBe(false);
    expect(noneOnWindows('int main() {}\n'), 'a file without a test is not asked').toBe(false);
  });
});
