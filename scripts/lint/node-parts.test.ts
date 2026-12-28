import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './node-parts.ts';

describe('node-parts', () => {
  it('flags the raw call, and a copy of the helper', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'auto x = 1;\nconst auto body = ts_node_child_by_field_name(node, "body", 4);\n',
      'engine/src/b.cpp':
        'TSNode field(TSNode node, std::string_view name) {\n  return parse::field(node, name);\n}\n' +
        'inline std::string_view type_of(TSNode node) {\n  return ts_node_type(node);\n}\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(['analysis/src/a.cpp:2', 'engine/src/b.cpp:1', 'engine/src/b.cpp:4']);
  });

  it('leaves the helper itself, a member of a class, what uses it, prose and the tests alone', async () => {
    const fx = await fixture({
      'analysis/include/analysis/parse/node_parts.hpp':
        'inline TSNode field(TSNode node, std::string_view name) {\n' +
        '  return ts_node_child_by_field_name(node, name.data(), 4);\n}\n',
      'analysis/src/generator.hpp':
        'class G {\n    TSNode field(TSNode n, const std::string& name) const;\n};\n',
      'analysis/src/a.cpp':
        'using parse::field;\nconst auto body = field(node, "body");\n// ts_node_child_by_field_name(n)\n',
      'tests/analysis/a_test.cpp': 'ts_node_child_by_field_name(node, "body", 4);\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
