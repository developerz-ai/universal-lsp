import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './array-iterators.ts';

describe('array-iterators', () => {
  it('flags a pointer bound to what is found in a std::array, over a line end too', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'constexpr std::array kBlocks{1, 2};\nconst auto* const at =\n    std::ranges::find_if(kBlocks, f);\n',
      'engine/src/b.cpp':
        'static const std::array<int, 2> table = {1, 2};\nconst int* p = table.begin();\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(['analysis/src/a.cpp:2', 'engine/src/b.cpp:2']);
  });

  it('leaves plain arrays, iterators held by auto, and data() alone', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'constexpr int kActs[]{1, 2};\nstd::array<int, 2> other{};\nconst auto* at = std::ranges::find(kActs, 1);\n',
      'analysis/src/b.cpp':
        'constexpr std::array kAll{1, 2};\nconst auto at = std::ranges::find(kAll, 1);\nconst int* p = kAll.data();\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
