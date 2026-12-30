import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './registered-tests.ts';

const files = async (tree: Record<string, string>) =>
  (await run((await fixture(tree)).root)).map((f) => f.file);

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

  it('holds here', async () => {
    expect(await run()).toEqual([]);
  });
});
