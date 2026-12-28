import { describe, expect, it } from 'bun:test';

import { includersOf, reachedFrom } from './includers.ts';

const TREE: Record<string, string> = {
  'engine/include/engine/base.hpp': '#pragma once\n',
  'engine/include/engine/mid.hpp': '#include "engine/base.hpp"\n',
  'engine/src/direct.cpp': '#include <string>\n  #  include <engine/base.hpp>\n',
  'engine/src/far.cpp': '#include "engine/mid.hpp"\n',
  'engine/src/said.cpp': '// see #include "engine/base.hpp"\n',
  'engine/src/cli/rows.hpp': '',
  'engine/src/lsp/rows.hpp': '#include "../cli/rows.hpp"\n',
  'engine/src/lsp/rows.cpp': '#include "rows.hpp"\n',
};
const includers = includersOf(Object.keys(TREE), (file) => TREE[file] ?? '');

describe('who includes a header', () => {
  it('is found through other headers, the nearest first', () => {
    expect(reachedFrom('engine/include/engine/base.hpp', includers)).toEqual([
      ['engine/include/engine/mid.hpp', 'engine/src/direct.cpp'],
      ['engine/src/far.cpp'],
    ]);
    expect(reachedFrom('engine/include/engine/none.hpp', includers)).toEqual([]);
  });

  it('is of the file beside it before one of that name elsewhere', () => {
    expect(reachedFrom('engine/src/lsp/rows.hpp', includers)).toEqual([
      ['engine/src/lsp/rows.cpp'],
    ]);
    expect(reachedFrom('engine/src/cli/rows.hpp', includers)).toEqual([
      ['engine/src/lsp/rows.hpp'],
      ['engine/src/lsp/rows.cpp'],
    ]);
  });

  it('ends where two headers include each other', () => {
    const ring: Record<string, string> = {
      'a.hpp': '#include "b.hpp"',
      'b.hpp': '#include "a.hpp"',
    };
    const both = includersOf(Object.keys(ring), (file) => ring[file] ?? '');
    expect(reachedFrom('a.hpp', both)).toEqual([['b.hpp']]);
  });
});
