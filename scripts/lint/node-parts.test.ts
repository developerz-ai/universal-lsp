import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './node-parts.ts';

async function flagged(files: Record<string, string>): Promise<string[]> {
  const fx = await fixture(files);
  return (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
}

describe('node-parts', () => {
  it('flags the raw call, and a copy of the helper as a function', async () => {
    expect(
      await flagged({
        'analysis/src/a.cpp':
          'auto x = 1;\nconst auto body = ts_node_child_by_field_name(node, "body", 4);\n',
        'engine/src/b.cpp':
          'TSNode field(TSNode node, std::string_view name) {\n  return parse::field(node, name);\n}\n' +
          'inline std::string_view type_of(TSNode node) {\n  return ts_node_type(node);\n}\n',
      }),
    ).toEqual(['analysis/src/a.cpp:2', 'engine/src/b.cpp:1', 'engine/src/b.cpp:4']);
  });

  it('flags it as a lambda, as a static member, and indented, whether it asks or not', async () => {
    expect(
      await flagged({
        'analysis/src/a.cpp':
          'bool loads(TSNode source) {\n  const auto type_of = [](TSNode node) {\n' +
          '    return ts_node_type(node);\n  };\n' +
          '  const auto field = [&](TSNode n, std::string_view of) { return get(n, of); };\n}\n',
        'analysis/src/b.hpp':
          'class Words {\n    static TSNode field(TSNode node, std::string_view name) {\n' +
          '        return get(node, name);\n    }\n};\n' +
          'namespace a {\n    TSNode field(TSNode node, std::string_view name);\n}\n',
      }),
    ).toEqual([
      'analysis/src/a.cpp:2',
      'analysis/src/a.cpp:5',
      'analysis/src/b.hpp:2',
      'analysis/src/b.hpp:7',
    ]);
  });

  it('flags what it does under any other name, and written out', async () => {
    expect(
      await flagged({
        'analysis/src/a.cpp':
          'Text kind(TSNode node) {\n  return ts_node_is_null(node) ? Text{} : Text(ts_node_type(node));\n}\n' +
          'const std::string_view up =\n    ts_node_is_null(p) ? "" : ts_node_type(p);\n' +
          'const auto other = ts_node_is_null(p) ? "" : ts_node_type(q);\n' +
          'out += ts_node_is_null(p) ? std::string{} : std::string(ts_node_type(p)) + " ";\n',
      }),
    ).toEqual(['analysis/src/a.cpp:2', 'analysis/src/a.cpp:5']);
  });

  it('leaves the helper itself, a const member, what uses it, prose and the tests alone', async () => {
    expect(
      await flagged({
        'analysis/include/analysis/parse/node_parts.hpp':
          'inline TSNode field(TSNode node, std::string_view name) {\n' +
          '  return ts_node_child_by_field_name(node, name.data(), 4);\n}\n',
        'analysis/src/generator.hpp':
          'class G {\n    TSNode field(TSNode n, const std::string& name) const;\n};\n',
        'analysis/src/generator.cpp':
          'TSNode G::field(TSNode n, const std::string& name) const {\n    return rule(n, name);\n}\n',
        'analysis/src/a.cpp':
          'using parse::field;\nconst auto body = field(node, "body");\n' +
          'return type_of(node) == "call";\n// ts_node_child_by_field_name(n)\n' +
          'return type_of(TSNode{});\nreturn field(TSNode(node), "body");\n',
        'tests/analysis/a_test.cpp': 'ts_node_child_by_field_name(node, "body", 4);\n',
      }),
    ).toEqual([]);
  });
});
