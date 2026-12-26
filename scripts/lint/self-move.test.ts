import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './self-move.ts';

describe('self-move', () => {
  it('flags a variable or a member that one side of a choice moves into itself', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'void f() {\n    kept = kept.found() ? std::move(kept) : std::move(other);\n}\n',
      'engine/src/b.cpp':
        'void g() {\n    a.b = c\n        ? make()\n        : std::move(a.b);\n}\n',
      'engine/src/c.hpp': 'inline void h() { x = std::move(x); }\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(['analysis/src/a.cpp:2', 'engine/src/b.cpp:2', 'engine/src/c.hpp:1']);
  });

  it('leaves what a call makes of it, another of the name, prose and the tests alone', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'x = f(std::move(x));\nx = c ? f(std::move(x)) : g();\nx = c ? std::move(y.x) : z;\n' +
        '// x = c ? std::move(x) : y;\nauto y = std::move(x);\nx = ns::move(x);\n',
      'tests/analysis/a_test.cpp': 'x = std::move(x);\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
