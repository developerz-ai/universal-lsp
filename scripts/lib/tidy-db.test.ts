import { describe, expect, it } from 'bun:test';
import { existsSync } from 'node:fs';

import { run } from './cmd.ts';
import type { CompileCommand } from './compile-commands.ts';
import { fixture } from './fixture.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { pchFree, writePchFreeDatabase } from './tidy-db.ts';

const PCH = '/b/tests/CMakeFiles/t.dir/cmake_pch.hxx';

describe('the compile database clang-tidy reads', () => {
  const copy = '/b/tidy-db/pch/0/cmake_pch.hxx';
  const argvOf = (entry: CompileCommand) => {
    const { database } = pchFree([entry], '/b/tidy-db');
    expect(database[0]?.command).toBeUndefined();
    return database[0]?.arguments;
  };

  it('names a copy of each precompiled header, with no compiled one beside it', () => {
    const { database, copies } = pchFree(
      [
        { directory: '/b', file: '/s/a.cpp', command: `c++ -Werror -include ${PCH} -c /s/a.cpp` },
        { directory: '/b', file: '/s/b.cpp', arguments: ['c++', '-include', PCH, '/s/b.cpp'] },
        { directory: '/b', file: '/s/c.cpp', command: 'c++ -include /s/own.h -c /s/c.cpp' },
      ],
      '/b/tidy-db',
    );
    expect(copies).toEqual([[PCH, copy]]);
    expect(database.map((e) => e.arguments)).toEqual([
      ['c++', '-Werror', '-include', copy, '-c', '/s/a.cpp'],
      ['c++', '-include', copy, '/s/b.cpp'],
      ['c++', '-include', '/s/own.h', '-c', '/s/c.cpp'],
    ]);
  });

  it('reads a quoted path as the shell does: a checkout with a space in it', () => {
    const spaced = '/my work/b/t.dir/cmake_pch.hxx';
    const { copies, database } = pchFree(
      [
        {
          directory: '/b',
          file: '/s/a.cpp',
          command: `c++ -include "${spaced}" -c "/my work/a.cpp"`,
        },
        { directory: '/b', file: '/s/b.cpp', command: `c++ -include '${spaced}' -c /s/b.cpp` },
      ],
      '/b/tidy-db',
    );
    expect(copies).toEqual([[spaced, copy]]);
    expect(database.map((e) => e.arguments)).toEqual([
      ['c++', '-include', copy, '-c', '/my work/a.cpp'],
      ['c++', '-include', copy, '-c', '/s/b.cpp'],
    ]);
  });

  it("drops a clang tree's compiled header and keeps its text, forwarded or not", () => {
    const pch = `${PCH}.pch`;
    const x = (flag: string) => ['-Xclang', flag];
    expect(
      argvOf({
        directory: '/b',
        file: '/s/a.cpp',
        command: `clang++ -Winvalid-pch -Xclang -include-pch -Xclang ${pch} -Xclang -include -Xclang ${PCH} -c /s/a.cpp`,
      }),
    ).toEqual(['clang++', '-Winvalid-pch', ...x('-include'), ...x(copy), '-c', '/s/a.cpp']);
    expect(
      argvOf({
        directory: '/b',
        file: '/s/a.cpp',
        arguments: ['clang++', '-include-pch', pch, '-include', PCH, '-c', '/s/a.cpp'],
      }),
    ).toEqual(['clang++', '-include', copy, '-c', '/s/a.cpp']);
  });

  it('refuses a database naming a precompiled header that is not there', async () => {
    const fx = await fixture({
      'b/compile_commands.json': JSON.stringify([
        { directory: '/b', file: '/s/a.cpp', command: `c++ -include ${PCH} -c /s/a.cpp` },
      ]),
    });
    try {
      await expect(writePchFreeDatabase(`${fx.root}/b`, `${fx.root}/b/tidy-db`)).rejects.toThrow(
        `${PCH} is missing`,
      );
    } finally {
      fx.dispose();
    }
  });
});

// A dev tree GCC compiled keeps GCC's .gch beside each cmake_pch.hxx. clang cannot read one,
// and under the tree's `-Werror -Winvalid-pch` failed every file whose flags came from such a
// target: headers, which borrow a stand-in's. CI's tidy tree builds none and reads the text.
// The one test here that runs the real compilers, so it compiles the least that shows it: a
// one-line header with no #include. clang refuses a .gch by its first bytes, whatever is in it,
// and with no library header to parse clang-tidy needs no GCC install found for it (tidy-gcc.ts).
// The project's own header (<string> and up) cost 10 s of CPU here, and timed out under load.
const tools = Bun.which('g++') !== null && Bun.which(PINNED_CLANG_TIDY) !== null;
describe.skipIf(!tools)("a GCC-built tree's precompiled header", () => {
  it('is read as the header it was built from, as in CI where none was built', async () => {
    const fx = await fixture({
      'my work/b/cmake_pch.hxx': '#define ONE 1\n',
      'my work/a.cpp': 'int main() { return ONE - 1; }\n',
    });
    // CMake quotes a path with a space in it: the checkout's own, here.
    const root = `${fx.root}/my work`;
    try {
      const header = `${root}/b/cmake_pch.hxx`;
      const built = await run(['g++', '-x', 'c++-header', header, '-o', `${header}.gch`]);
      expect(built.code).toBe(0);
      const flags = `-std=c++20 -Werror -Winvalid-pch -include "${header}"`;
      const entry = { directory: root, file: `${root}/a.cpp`, command: `g++ ${flags} -c a.cpp` };
      await Bun.write(`${root}/b/compile_commands.json`, JSON.stringify([entry]));
      const tidy = (db: string) =>
        run([PINNED_CLANG_TIDY, '-p', db, '--checks=-*,bugprone-*', `${root}/a.cpp`]);
      const refused = await tidy(`${root}/b`);
      expect(refused.code).not.toBe(0);
      expect(refused.stdout + refused.stderr).toContain('is not a clang PCH file');
      await writePchFreeDatabase(`${root}/b`, `${root}/b/tidy-db`);
      expect(existsSync(`${root}/b/tidy-db/pch/0/cmake_pch.hxx.gch`)).toBe(false);
      expect((await tidy(`${root}/b/tidy-db`)).code).toBe(0);
    } finally {
      fx.dispose();
    }
  });
});
