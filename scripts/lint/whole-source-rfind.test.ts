import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './whole-source-rfind.ts';

describe('whole-source-rfind', () => {
  it('flags a substring rfind on whole-file text in analysis/ and engine/', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp': 'const auto at = source.rfind(receiver, range.begin);\n',
      'analysis/src/b.hpp': 'auto x = source_.rfind("::");\n',
      'engine/src/c.cpp': 'auto y = text\n    .rfind(name);\n',
      'engine/include/engine/d.hpp': 'auto z = contents->rfind(std::string_view{"end"});\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'analysis/src/a.cpp:1',
      'analysis/src/b.hpp:1',
      'engine/include/engine/d.hpp:1',
      'engine/src/c.cpp:1',
    ]);
    fx.dispose();
  });

  it('leaves a char needle, other receivers, prose and other trees alone', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        "auto n = source.rfind('\\n', at);\nauto s = text.rfind('\\\\');\n" +
        "auto m = source.rfind( '\\n', at);\nauto k = text.rfind(\n    '/');\n" +
        'auto c = path.rfind("::");\nauto d = my_source.rfind(name);\n' +
        '// source.rfind(receiver) scans forward on libc++\n',
      'tests/analysis/a_test.cpp': 'source.rfind(name);\n',
      'graph-lite/src/a.cpp': 'source.rfind(name);\n',
    });
    expect(await run(fx.root)).toEqual([]);
    fx.dispose();
  });

  it('reads a comment as a blank, a prefixed char as a char, a splice as more of the same', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'return/**/source.rfind(name);\n' +
        "auto c = u8'x'; auto n = source.rfind(name);\n" +
        'auto s = "one \\\nsource.rfind(name)";\n' +
        '// a comment \\\nsource.rfind(name)\n' +
        'auto w = text.rfind(name);\n',
      'analysis/src/b.cpp': "auto at = text.rfind(L'/');\nauto b = text.rfind(u8'/');\n",
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(['analysis/src/a.cpp:1', 'analysis/src/a.cpp:2', 'analysis/src/a.cpp:7']);
    fx.dispose();
  });

  it('reads code, not what a literal or a comment holds', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'const auto url = "https://x"; auto at = source.rfind("x");\n' +
        "auto c = '\"'; auto d = text.rfind(name);\n" +
        'auto e = R"(not "a comment // here)"; auto f = source.rfind(name);\n',
      'analysis/src/b.cpp':
        'throw Error("Avoid source.rfind(name)");\n' +
        "auto q = '/'; // source.rfind(name)\n" +
        'auto r = R"x(text.rfind(name))x";\n' +
        '/* source.rfind(name)\n   text.rfind(name) */\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(['analysis/src/a.cpp:1', 'analysis/src/a.cpp:2', 'analysis/src/a.cpp:3']);
    fx.dispose();
  });
});
