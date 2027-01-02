import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './peak-memory.ts';

describe('peak-memory', () => {
  it('flags a suite that reads the peak and shares its process, and passes the others', async () => {
    const fx = await fixture({
      'tests/analysis/CMakeLists.txt':
        '# suites\nULSP_ADD_TEST (one\n    SOURCES plain.cpp peak.cpp\n    LINK    ulsp::analysis)\n' +
        'ulsp_add_test(two\n    SOURCES peak.cpp\n    ISOLATED "a test reads the peak")\n' +
        'ulsp_add_test(three SOURCES plain.cpp)\n',
      'tests/analysis/peak.cpp': 'long peak() { return usage.ru_maxrss; }\n',
      'tests/analysis/plain.cpp': '// ru_maxrss is only named here\nTEST(A, B) {}\n',
    });
    const found = await run(fx.root);
    expect(found.map((f) => `${f.file}:${f.line}`)).toEqual(['tests/analysis/CMakeLists.txt:2']);
    expect(found[0]?.message).toContain('ulsp_add_test(one): peak.cpp');
  });

  it('holds here', async () => {
    expect(await run()).toEqual([]);
  });
});
