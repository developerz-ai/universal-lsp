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
