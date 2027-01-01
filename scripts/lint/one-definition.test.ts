import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { definitions, run } from './one-definition.ts';

const inside = (body: string, namespace = 'ulsp::indexer') =>
  `namespace ${namespace} {\n\n${body}\n} // namespace ${namespace}\n`;
const DIRECTORY = 'std::string_view directory_of(std::string_view path) {\n    return path;\n}\n';

const flagged = async (files: Record<string, string>) => {
  const { root } = await fixture(files);
  return (await run(root)).map(({ file, line }) => `${file}:${line}`);
};

describe('one-definition', () => {
  it('flags an inline function of a header that another file defines too', async () => {
    const files = {
      'engine/src/index/gone_uses.hpp': inside(`inline ${DIRECTORY}`),
      'engine/src/index/type_scopes.cpp': inside(DIRECTORY),
    };
    expect(await flagged(files)).toEqual(['engine/src/index/type_scopes.cpp:3']);
  });

  it('knows a function by its namespace and its types, not by the names of its parameters', async () => {
    const one = inside('int size(const Row& row, int n = 3) {\n}\n');
    const with_ = (other: string) => flagged({ 'engine/a.cpp': one, 'engine/b.cpp': other });
    expect(await with_(inside('int\nsize(const Row &r,\n     int) {\n}\n'))).toEqual([
      'engine/b.cpp:4',
    ]);
    expect(await with_(inside('int size(const Row& row) {\n}\n'))).toEqual([]);
    expect(await with_(inside('int size(const Row& row, int n) {\n}\n', 'ulsp::edit'))).toEqual([]);
  });

  it('takes nothing in a comment for one', async () => {
    const files = {
      'engine/a.cpp': inside('/* As it was:\nint size() {\n}\n*/\nint of() {\n}\n'),
      'engine/b.cpp': inside('int size() {\n}\n'),
    };
    expect(await flagged(files)).toEqual([]);
  });

  it('keeps the type of a parameter without a name', async () => {
    const with_ = (one: string, other: string) =>
      flagged({
        'engine/a.cpp': inside(`void put(${one}) {\n}\n`),
        'engine/b.cpp': inside(`void put(${other}) {\n}\n`),
      });
    expect(await with_('const int', 'const long')).toEqual([]);
    expect(await with_('const Row', 'const Till')).toEqual([]);
    expect(await with_('unsigned long', 'unsigned int')).toEqual([]);
    expect(await with_('struct Row', 'struct Row row')).toEqual(['engine/b.cpp:3']);
    expect(await with_('unsigned', 'unsigned n')).toEqual(['engine/b.cpp:3']);
  });

  it("lets a file have its own, and each platform's file the same", async () => {
    const own = `namespace ulsp::indexer {\nnamespace {\n\n${DIRECTORY}\n} // namespace\n} // namespace ulsp::indexer\n`;
    const all = inside(DIRECTORY);
    expect(await flagged({ 'engine/a.cpp': own, 'engine/b.cpp': all })).toEqual([]);
    expect(await flagged({ 'engine/a_win.cpp': all, 'engine/a_posix.cpp': all })).toEqual([]);
    expect(await flagged({ 'engine/a_win.cpp': all, 'engine/b.cpp': all })).toEqual([
      'engine/b.cpp:3',
    ]);
  });

  it('leaves a static function to its file, wherever the word stands', async () => {
    for (const own of [
      'static int helper() {',
      '[[maybe_unused]] static int helper() {',
      '[[maybe_unused]]\nstatic int helper() {',
      'inline static int helper() {',
      'static int\nhelper() {',
    ]) {
      const text = inside(`${own}\n    return 0;\n}\n`);
      const found = await flagged({ 'engine/a.cpp': text, 'engine/b.cpp': text });
      expect({ own, found }).toEqual({ own, found: [] });
    }
    const shared = inside('[[nodiscard]] int helper() {\n    return 0;\n}\n');
    expect(await flagged({ 'engine/a.cpp': shared, 'engine/b.cpp': shared })).toEqual([
      'engine/b.cpp:3',
    ]);
  });

  it('reads no declaration, no method and nothing after the namespace', () => {
    const text = `${inside('int size(int n);\nstatic int own(int n) {\n}\nstruct Row {\n    int size() {\n    }\n};\nvoid Row::go(int n) {\n}\n')}int main(int argc) {\n}\n`;
    expect([...definitions(text).keys()]).toEqual([]);
  });
});
