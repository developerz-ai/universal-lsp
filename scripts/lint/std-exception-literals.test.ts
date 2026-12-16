import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './std-exception-literals.ts';

describe('std-exception-literals', () => {
  it('flags a message that could hold a name', async () => {
    const fx = await fixture({
      'engine/src/a.cpp': 'int x;\nthrow std::out_of_range("no " + path);\n',
      'graph-lite/src/b.cpp': 'throw std::length_error(\n    message);\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(['engine/src/a.cpp:2', 'graph-lite/src/b.cpp:1']);
  });

  it('leaves literals, other types and prose alone', async () => {
    const fx = await fixture({
      'graph-lite/src/b.cpp':
        'throw std::length_error("too " "long (4 GiB)");\nthrow std::logic_error{"never"};\n',
      'engine/src/a.cpp': 'throw core::IoError(a, b, c);\n// throw std::logic_error(path);\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
