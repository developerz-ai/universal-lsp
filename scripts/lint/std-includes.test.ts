import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './std-includes.ts';

const found = async (files: Record<string, string>) =>
  (await run((await fixture(files)).root)).map(({ file, line, message }) => [
    `${file}:${line}`,
    /<(\w+)>/.exec(message)?.[1],
  ]);

describe('std-includes', () => {
  it('names the header of a name nothing includes, once a file', async () => {
    expect(
      await found({
        'engine/src/a.cpp':
          '#include <vector>\nstd::vector<int> v;\nauto e = std::prev(v.end());\nauto f = std::prev(e);\n',
        'analysis/src/b.cpp': 'auto r = std::ranges::subrange(a, b);\n',
        'graph-lite/src/c.hpp': 'std::filesystem::path p;\n',
      }),
    ).toEqual([
      ['analysis/src/b.cpp:1', 'ranges'],
      ['engine/src/a.cpp:3', 'iterator'],
      ['graph-lite/src/c.hpp:1', 'filesystem'],
    ]);
  });

  it('counts what our own headers include, however they are found', async () => {
    expect(
      await found({
        'engine/include/engine/deep.hpp': '#include <cctype>\n',
        'engine/include/engine/a.hpp': '#include "engine/deep.hpp"\n#include "engine/a.hpp"\n',
        'engine/src/lsp/near.hpp': '#include <ranges>\n',
        'engine/src/lsp/x.cpp':
          '#include <engine/a.hpp>\n#include "near.hpp"\nint y = std::tolower(c);\nauto z = std::next(i);\n',
      }),
    ).toEqual([]);
  });

  it('tells names apart that begin alike', async () => {
    expect(
      await found({
        'cli/a.cpp': 'std::string_view a;\nstd::ranges::sort(b);\nstd::chrono::floor<days>(c);\n',
      }),
    ).toEqual([
      ['cli/a.cpp:1', 'string_view'],
      ['cli/a.cpp:2', 'algorithm'],
      ['cli/a.cpp:3', 'chrono'],
    ]);
  });

  it('leaves alone names of others, comments, literals and what every container declares', async () => {
    expect(
      await found({
        'daemon/a.cpp':
          'my::vector v; // std::vector\nauto s = "std::map";\nauto t = std::move(v);\nstd::size_t n;\n',
      }),
    ).toEqual([]);
  });
});
