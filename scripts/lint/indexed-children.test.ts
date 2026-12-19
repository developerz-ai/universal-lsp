import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './indexed-children.ts';

describe('indexed-children', () => {
  it('flags a child read by a computed index, across lines too', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'for (i = 0; i < n; ++i) {\n  f(ts_node_named_child(node, i));\n}\n' +
        'auto last = ts_node_child(node,\n    ts_node_child_count(node) - 1);\n',
      'engine/src/b.cpp':
        'const char* f = ts_node_field_name_for_child(n, k);\n' +
        'const char* g = ts_node_field_name_for_named_child(n, k);\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'analysis/src/a.cpp:2',
      'analysis/src/a.cpp:4',
      'engine/src/b.cpp:1',
      'engine/src/b.cpp:2',
    ]);
  });

  it('leaves literal indices, counts, prose and the tests alone', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'const auto first = ts_node_named_child(node, 0);\n' +
        'const auto n = ts_node_named_child_count(node);\n' +
        '// ts_node_child(node, i) walks from the first child\n',
      'tests/analysis/a_test.cpp': 'ts_node_child(node, i);\n',
      'analysis/include/analysis/parse/children.hpp': 'ts_node_named_child(node_, index_);\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
