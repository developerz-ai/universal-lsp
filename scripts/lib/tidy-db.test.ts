import { describe, expect, it } from 'bun:test';

import { run } from './cmd.ts';
import { argvOf } from './compile-commands.ts';
import { fixture } from './fixture.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { pchFree, writePchFreeDatabase } from './tidy-db.ts';

const PCH = '/b/tests/CMakeFiles/t.dir/cmake_pch.hxx';

describe('the compile database clang-tidy reads', () => {
  it('names no precompiled header, and keeps an include that is not one', () => {
    expect(pchFree(['c++', '-Werror', '-include', PCH, '-c', '/s/a.cpp'])).toEqual([
      'c++',
      '-Werror',
      '-c',
      '/s/a.cpp',
    ]);
    const own = ['c++', '-include', '/s/own.h', '-c', '/s/c.cpp'];
    expect(pchFree(own)).toEqual(own);
    const forwarded = ['clang++', '-Xclang', '-include', '-Xclang', '/s/own.h', '/s/c.cpp'];
    expect(pchFree(forwarded)).toEqual(forwarded);
  });

  it('reads a quoted path as the shell does: a checkout with a space in it', () => {
    for (const quote of ['"', "'"]) {
      const command = `c++ -include ${quote}/my work/b/t.dir/cmake_pch.hxx${quote} -c /s/a.cpp`;
      expect(pchFree(argvOf({ directory: '/b', file: '/s/a.cpp', command }))).toEqual([
        'c++',
        '-c',
        '/s/a.cpp',
      ]);
    }
  });

  it("drops a clang tree's compiled header and its text, forwarded or not", () => {
    const pch = `${PCH}.pch`;
    const x = (...words: string[]) => words.flatMap((word) => ['-Xclang', word]);
    expect(
      pchFree([
        'clang++',
        '-Winvalid-pch',
        ...x('-include-pch', pch, '-include', PCH, '-fno-pch-timestamp'),
        '/s/a.cpp',
      ]),
    ).toEqual(['clang++', '-Winvalid-pch', ...x('-fno-pch-timestamp'), '/s/a.cpp']);
    expect(pchFree(['clang++', '-include-pch', pch, '-include', PCH, '/s/a.cpp'])).toEqual([
      'clang++',
      '/s/a.cpp',
    ]);
  });
});

// A dev tree GCC compiled keeps GCC's .gch beside each cmake_pch.hxx. clang cannot read one,
// and under the tree's `-Werror -Winvalid-pch` failed every file whose flags came from such a
// target: headers, which borrow a stand-in's.
// The one test here that runs the real compilers, so it compiles the least that shows it: a
// one-line header with no #include. clang refuses a .gch by its first bytes, whatever is in it,
// and with no library header to parse clang-tidy needs no GCC install found for it (tidy-gcc.ts).
// The project's own header (<string> and up) cost 10 s of CPU here, and timed out under load.
const tools = Bun.which('g++') !== null && Bun.which(PINNED_CLANG_TIDY) !== null;
describe.skipIf(!tools)("a GCC-built tree's precompiled header", () => {
  it('is not read: a file that names what it uses passes, one that forgot fails', async () => {
    const fx = await fixture({
      'my work/b/cmake_pch.hxx': '#include "one.h"\n',
      'my work/b/one.h': '#pragma once\n#define ONE 1\n',
      'my work/a.cpp': '#include "b/one.h"\nint main() { return ONE - 1; }\n',
      'my work/forgot.cpp': 'int main() { return ONE - 1; }\n',
    });
    // CMake quotes a path with a space in it: the checkout's own, here.
    const root = `${fx.root}/my work`;
    try {
      const header = `${root}/b/cmake_pch.hxx`;
      const built = await run(['g++', '-x', 'c++-header', header, '-o', `${header}.gch`]);
      expect(built.code).toBe(0);
      const flags = `-std=c++20 -Werror -Winvalid-pch -include "${header}"`;
      const entries = ['a.cpp', 'forgot.cpp'].map((name) => ({
        directory: root,
        file: `${root}/${name}`,
        command: `g++ ${flags} -c ${name}`,
      }));
      await Bun.write(`${root}/b/compile_commands.json`, JSON.stringify(entries));
      const tidy = (db: string, name = 'a.cpp') =>
        run([PINNED_CLANG_TIDY, '-p', db, '--checks=-*,bugprone-*', `${root}/${name}`]);
      const refused = await tidy(`${root}/b`);
      expect(refused.code).not.toBe(0);
      expect(refused.stdout + refused.stderr).toContain('is not a clang PCH file');
      await writePchFreeDatabase(`${root}/b`, `${root}/b/tidy-db`);
      expect((await tidy(`${root}/b/tidy-db`)).code).toBe(0);
      const forgot = await tidy(`${root}/b/tidy-db`, 'forgot.cpp');
      expect(forgot.stdout + forgot.stderr).toContain("undeclared identifier 'ONE'");
    } finally {
      fx.dispose();
    }
  });
});
