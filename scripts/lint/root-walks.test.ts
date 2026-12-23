import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './root-walks.ts';

describe('root-walks', () => {
  it('flags a parent or a sibling asked of tree-sitter', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'const auto up = ts_node_parent(node);\n' +
        'for (auto at = ts_node_prev_named_sibling(node); !ts_node_is_null(at);\n' +
        '     at = ts_node_prev_named_sibling(at)) {\n}\n' +
        'std::ranges::transform(nodes, out, ts_node_next_sibling);\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'analysis/src/a.cpp:1',
      'analysis/src/a.cpp:2',
      'analysis/src/a.cpp:3',
      'analysis/src/a.cpp:5',
    ]);
  });

  it('leaves the cache, cursors, prose and other directories alone', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'more = ts_tree_cursor_goto_next_sibling(cursor.get());\n' +
        '// ts_node_parent(node) walks from the root\n' +
        'const auto up = parse::parent_of(node);\n',
      'analysis/src/parse/parent_cache.cpp': 'return ts_node_parent(node);\n',
      'engine/src/lsp/syntax.cpp': 'node = ts_node_parent(node);\n', // one place, once a request
      'tests/analysis/a_test.cpp': 'ts_node_parent(node);\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
