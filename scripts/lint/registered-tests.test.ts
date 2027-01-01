import { describe, expect, it } from 'bun:test';
import { posix } from 'node:path';

import { fixture } from '../lib/fixture.ts';
import { run } from './registered-tests.ts';

/** What is found in `tree`, whose first CMakeLists.txt leads to every other unless it is given. */
const findings = async (tree: Record<string, string>) => {
  const lists = Object.keys(tree).filter((path) => path.endsWith('/CMakeLists.txt'));
  const all = lists.map((path) => `add_subdirectory(${posix.dirname(path)})\n`).join('');
  return run((await fixture({ 'CMakeLists.txt': all, ...tree })).root);
};
const files = async (tree: Record<string, string>) => (await findings(tree)).map((f) => f.file);

describe('registered-tests', () => {
  it('flags a test file that no list names, or only a comment does', async () => {
    const found = await files({
      'tests/engine/CMakeLists.txt':
        'ulsp_add_test(one SOURCES a_test.cpp "b_test.cc" # c_test.cpp\n)\n',
      'tests/engine/a_test.cpp': '',
      'tests/engine/b_test.cc': '',
      'tests/engine/c_test.cpp': '',
      'tests/engine/fixture.cpp': '',
    });
    expect(found).toEqual(['tests/engine/c_test.cpp']);
  });

  it('fills a loop pattern with the words of its list, and with nothing else', async () => {
    const found = await files({
      'tests/engine/CMakeLists.txt':
        // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
        'foreach(suite tools write)\n    ulsp_add_test(x SOURCES mcp_${suite}_test.cpp)\nendforeach()\n',
      'tests/engine/mcp_tools_test.cpp': '',
      'tests/engine/mcp_rival_test.cpp': '',
      'tests/engine/tools_test.cpp': '',
    });
    expect(found).toEqual(['tests/engine/mcp_rival_test.cpp', 'tests/engine/tools_test.cpp']);
  });

  it('fills a pattern from the loop it stands in, and from no other list of the file', async () => {
    const found = await files({
      'tests/engine/CMakeLists.txt': [
        'set(owner rival)',
        'set(suites tools)',
        'list(APPEND suites write)',
        'foreach(suite IN LISTS suites ITEMS zero)',
        // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
        '    ulsp_add_test(x SOURCES mcp_${suite}_test.cpp)',
        'endforeach()',
        'foreach(suite late)',
        'endforeach()',
      ].join('\n'),
      ...Object.fromEntries(
        ['tools', 'write', 'zero', 'rival', 'late'].map((word) => [
          `tests/engine/mcp_${word}_test.cpp`,
          '',
        ]),
      ),
    });
    expect(found).toEqual(['tests/engine/mcp_late_test.cpp', 'tests/engine/mcp_rival_test.cpp']);
  });

  it('runs no loop over nothing, and each loop over what may be something', async () => {
    const loop = (before: string, over = 'IN LISTS parts') =>
      files({
        'CMakeLists.txt': 'add_subdirectory(tests)\n',
        'tests/CMakeLists.txt':
          `${before}\nforeach(part ${over})\n  foreach(x a b)\n  endforeach()\n` +
          '  add_subdirectory(late)\nendforeach()\nulsp_add_test(one SOURCES a_test.cpp)\n',
        'tests/a_test.cpp': '',
        'tests/late/CMakeLists.txt': 'ulsp_add_test(two SOURCES b_test.cpp)\n',
        'tests/late/b_test.cpp': '',
      });
    for (const nothing of ['set(parts)', 'set(parts "")'])
      expect({ nothing, found: await loop(nothing) }).toEqual({
        nothing,
        found: ['tests/late/b_test.cpp'],
      });
    expect(await loop('', '')).toEqual(['tests/late/b_test.cpp']);
    for (const something of [
      '# parts is of the file above',
      'set(parts)\nlist(APPEND parts a)',
      'set(parts)\nfile(GLOB parts *.txt)',
      'if(WIN32)\n  set(parts a)\nelse()\n  set(parts)\nendif()',
      'if(WIN32)\n  set(parts a)\nelse()\n  set(parts "")\nendif()',
      'if(WIN32)\n  set(parts)\nendif()',
    ])
      expect({ something, found: await loop(something) }).toEqual({ something, found: [] });
  });

  it('wants the file itself among what is built, and not one of its name or a mention', async () => {
    const found = await files({
      'tests/CMakeLists.txt':
        // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
        'ulsp_add_test(one SOURCES types/a_test.cpp "${CMAKE_CURRENT_SOURCE_DIR}/b_test.cpp")\n' +
        'set_source_files_properties(c_test.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)\n',
      'tests/types/a_test.cpp': '',
      'tests/other/a_test.cpp': '',
      'tests/a_test.cpp': '',
      'tests/b_test.cpp': '',
      'tests/c_test.cpp': '',
    });
    expect(found).toEqual(['tests/a_test.cpp', 'tests/c_test.cpp', 'tests/other/a_test.cpp']);
  });

  it('takes nothing from the body of a function or a macro, which may never be called', async () => {
    const found = await files({
      'tests/CMakeLists.txt':
        'function(helper)\n  add_executable(helper a_test.cpp)\nendfunction()\n' +
        'macro(other)\n  add_executable(other b_test.cpp)\nendmacro()\n' +
        'add_executable(real c_test.cpp)\n',
      'tests/a_test.cpp': '',
      'tests/b_test.cpp': '',
      'tests/c_test.cpp': '',
    });
    expect(found).toEqual(['tests/a_test.cpp', 'tests/b_test.cpp']);
  });

  it('takes the list of a directory above, and none of one beside it', async () => {
    const found = await files({
      'tests/CMakeLists.txt': 'ulsp_add_test(one SOURCES types/a_test.cpp)\n',
      'tests/other/CMakeLists.txt': 'ulsp_add_test(two SOURCES b_test.cpp)\n',
      'tests/other/b_test.cpp': '',
      'tests/types/a_test.cpp': '',
      'tests/types/b_test.cpp': '',
    });
    expect(found).toEqual(['tests/types/b_test.cpp']);
  });

  it('flags what a CMakeLists.txt builds that no add_subdirectory leads to, and names that one', async () => {
    const found = await findings({
      'CMakeLists.txt': 'if(BUILD_TESTS)\n  add_subdirectory(tests)\nendif()\n',
      'tests/CMakeLists.txt':
        'foreach(part engine more)\n' +
        // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
        '  add_subdirectory(${part})\nendforeach()\n# add_subdirectory(late)\n' +
        'function(more)\n  add_subdirectory(called)\nendfunction()\n',
      'tests/engine/CMakeLists.txt': 'ulsp_add_test(one SOURCES a_test.cpp)\n',
      'tests/engine/a_test.cpp': '',
      'tests/more/CMakeLists.txt': 'ulsp_add_test(four SOURCES d_test.cpp)\n',
      'tests/more/d_test.cpp': '',
      'tests/late/CMakeLists.txt': 'ulsp_add_test(two SOURCES b_test.cpp)\n',
      'tests/late/b_test.cpp': '',
      'tests/called/CMakeLists.txt': 'ulsp_add_test(three SOURCES c_test.cpp)\n',
      'tests/called/c_test.cpp': '',
    });
    expect(found.map(({ file }) => file)).toEqual([
      'tests/called/c_test.cpp',
      'tests/late/b_test.cpp',
    ]);
    expect(found[1]?.message).toContain('in tests/late/CMakeLists.txt, which no add_subdirectory');
  });

  it('is red without a first CMakeLists.txt: every test would be one that nothing builds', async () => {
    const { root } = await fixture({ 'tests/a_test.cpp': '' });
    expect((await run(root)).map(({ file }) => file)).toEqual(['CMakeLists.txt']);
  });

  it('holds here', async () => {
    expect(await run()).toEqual([]);
  });
});
