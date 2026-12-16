import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './no-call-once.ts';

describe('no-call-once', () => {
  it('flags the call and the flag in every product tree', async () => {
    const fx = await fixture({
      'engine/src/a.cpp': 'static std::once_flag f;\nstd::call_once(f, [] {});\n',
      'analysis/include/b.hpp': 'mutable std::once_flag once_;\n',
      'graph-lite/src/c.cpp': 'pthread_once(&o, init);\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'analysis/include/b.hpp:1',
      'engine/src/a.cpp:1',
      'engine/src/a.cpp:2',
      'graph-lite/src/c.cpp:1',
    ]);
  });

  it('leaves prose, core::Once and the tests alone', async () => {
    const fx = await fixture({
      'engine/include/engine/core/once.hpp': '// `std::call_once` for a throwing function\n',
      'engine/src/a.cpp': 'core::Once once;\nonce.call([] {});\n',
      'tests/engine/a_test.cpp': 'std::call_once(f, [] {});\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
