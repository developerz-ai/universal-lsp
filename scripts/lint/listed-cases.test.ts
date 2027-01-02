import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './listed-cases.ts';

const LISTED = 'INSTANTIATE_TEST_SUITE_P(Every, Thing,\n    ::testing::ValuesIn(builtin_ids()));\n';
const suite = (name: string, flag = '') =>
  `ulsp_add_test(${name}${flag}\n    SOURCES a_test.cpp ${name}.cpp  # ( a comment\n    LINK    ulsp::analysis)\n`;

describe('listed-cases', () => {
  it('flags a suite whose cases are a list, by its registration, and passes one that says so', async () => {
    const fx = await fixture({
      'tests/analysis/CMakeLists.txt':
        suite('one') + suite('two', ' LISTED_CASES') + suite('three'),
      'tests/analysis/one.cpp': LISTED,
      'tests/analysis/two.cpp': LISTED.replace('ValuesIn(', 'ValuesIn ('),
      'tests/analysis/three.cpp': '// ValuesIn(is only named here)\nTEST(A, B) {}\n',
      'tests/analysis/a_test.cpp': 'Values("a", "b")',
    });
    const found = await run(fx.root);
    expect(found.map((f) => `${f.file}:${f.line}`)).toEqual(['tests/analysis/CMakeLists.txt:1']);
    expect(found[0]?.message).toContain('ulsp_add_test(one)');
    expect(found[0]?.message).toContain('one.cpp');
  });

  it('reads a suite and its source however they are written: in capitals, quoted, or C', async () => {
    const fx = await fixture({
      'tests/engine/CMakeLists.txt':
        'ulsp_add_test(one SOURCES "one.cpp")\nULSP_ADD_TEST (two\n  SOURCES two.cc\n  LINK x)\n',
      'tests/engine/one.cpp': LISTED,
      'tests/engine/two.cc': LISTED,
    });
    expect((await run(fx.root)).map((f) => f.line)).toEqual([1, 2]);
  });

  it('flags a flag that no list explains: each one costs a link at every library change', async () => {
    const fx = await fixture({
      'tests/engine/text/CMakeLists.txt': `\n${suite('one', '\n    LISTED_CASES')}`,
      'tests/engine/text/one.cpp': 'TEST(A, B) {}\n',
      'tests/engine/text/a_test.cpp': '',
    });
    expect((await run(fx.root)).map((f) => f.line)).toEqual([2]);
  });

  it('holds here', async () => {
    expect(await run()).toEqual([]);
  });
});
