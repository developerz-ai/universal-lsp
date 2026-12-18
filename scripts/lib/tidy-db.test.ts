import { describe, expect, it } from 'bun:test';
import { existsSync } from 'node:fs';

import { run } from './cmd.ts';
import { fixture } from './fixture.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { pchFree, writePchFreeDatabase } from './tidy-db.ts';
import { gccArgs } from './tidy-gcc.ts';

const PCH = '/b/tests/CMakeFiles/t.dir/cmake_pch.hxx';

describe('the compile database clang-tidy reads', () => {
  it('names a copy of each precompiled header, with no compiled one beside it', () => {
    const { database, copies } = pchFree(
      [
        { directory: '/b', file: '/s/a.cpp', command: `c++ -Werror -include ${PCH} -c /s/a.cpp` },
        { directory: '/b', file: '/s/b.cpp', arguments: ['c++', '-include', PCH, '/s/b.cpp'] },
        { directory: '/b', file: '/s/c.cpp', command: 'c++ -include /s/own.h -c /s/c.cpp' },
      ],
      '/b/tidy-db',
    );
    const copy = '/b/tidy-db/pch/0/cmake_pch.hxx';
    expect(copies).toEqual([[PCH, copy]]);
    expect(database.map((e) => e.command ?? e.arguments?.join(' '))).toEqual([
      `c++ -Werror -include ${copy} -c /s/a.cpp`,
      `c++ -include ${copy} /s/b.cpp`,
      'c++ -include /s/own.h -c /s/c.cpp',
    ]);
  });
});

// A dev tree GCC compiled keeps GCC's .gch beside each cmake_pch.hxx. clang cannot read one,
// and under the tree's `-Werror -Winvalid-pch` failed every file whose flags came from such a
// target: headers, which borrow a stand-in's. CI's tidy tree builds none and reads the text.
const tools = Bun.which('g++') !== null && Bun.which(PINNED_CLANG_TIDY) !== null;
describe.skipIf(!tools)("a GCC-built tree's precompiled header", () => {
  it('is read as the header it was built from, as in CI where none was built', async () => {
    const fx = await fixture({
      'b/cmake_pch.hxx': '#include <string>\n',
      'a.cpp': 'int main() { std::string s; return static_cast<int>(s.size()); }\n',
    });
    try {
      const header = `${fx.root}/b/cmake_pch.hxx`;
      const built = await run([
        'g++',
        '-std=c++20',
        '-x',
        'c++-header',
        header,
        '-o',
        `${header}.gch`,
      ]);
      expect(built.code).toBe(0);
      const flags = `-std=c++20 -Werror -Winvalid-pch -include ${header}`;
      const entry = {
        directory: fx.root,
        file: `${fx.root}/a.cpp`,
        command: `g++ ${flags} -c a.cpp`,
      };
      await Bun.write(`${fx.root}/b/compile_commands.json`, JSON.stringify([entry]));
      const gcc = await gccArgs();
      const tidy = (db: string) =>
        run([PINNED_CLANG_TIDY, '-p', db, '--checks=-*,bugprone-*', ...gcc, `${fx.root}/a.cpp`]);
      const refused = await tidy(`${fx.root}/b`);
      expect(refused.code).not.toBe(0);
      expect(refused.stdout + refused.stderr).toContain('is not a clang PCH file');
      await writePchFreeDatabase(`${fx.root}/b`, `${fx.root}/b/tidy-db`);
      expect(existsSync(`${fx.root}/b/tidy-db/pch/0/cmake_pch.hxx.gch`)).toBe(false);
      expect((await tidy(`${fx.root}/b/tidy-db`)).code).toBe(0);
    } finally {
      fx.dispose();
    }
    // Two clang-tidy runs over <string>: past 5 s on a loaded machine.
  }, 60_000);

  it('refuses a database naming a precompiled header that is not there', async () => {
    const fx = await fixture({
      'b/compile_commands.json': JSON.stringify([
        { directory: '/b', file: '/s/a.cpp', command: `c++ -include ${PCH} -c /s/a.cpp` },
      ]),
    });
    try {
      expect(writePchFreeDatabase(`${fx.root}/b`, `${fx.root}/b/tidy-db`)).rejects.toThrow(
        `${PCH} is missing`,
      );
    } finally {
      fx.dispose();
    }
  });
});
