import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './windows-macros.ts';

describe('windows-macros', () => {
  it('flags the name in headers and in the sources of Windows', async () => {
    const fx = await fixture({
      'analysis/include/a.hpp': 'struct A {\n  void near(int x) const;\n};\n',
      'engine/src/b_win.cpp': 'const auto far = 1;\n',
      'graph-lite/include/c.h': 'int far;\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'analysis/include/a.hpp:2',
      'engine/src/b_win.cpp:1',
      'graph-lite/include/c.h:1',
    ]);
  });

  it('leaves prose, strings, longer names and locals elsewhere alone', async () => {
    const fx = await fixture({
      'analysis/include/a.hpp': '/// The one near it.\nvoid near_names(int x);\n',
      'engine/include/b.hpp': 'constexpr auto kWord = "near";\n',
      'engine/src/b.cpp': 'const auto near = 1;\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
