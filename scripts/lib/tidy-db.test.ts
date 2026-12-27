import { describe, expect, it } from 'bun:test';

import { run } from './cmd.ts';
import { argvOf } from './compile-commands.ts';
import { fixture } from './fixture.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { compileFlags } from './tidy-cache.ts';
import { missingEntries, pchFree, standIn, TidyDbError, writeTidyDatabase } from './tidy-db.ts';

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

describe('debug info', () => {
  // `-gz=zstd` came to every command, no finding could change, and main and each pull request
  // linted all 1,353 sources again.
  it('is in no flag that a verdict is keyed on', async () => {
    const flags = ['-gsplit-dwarf', '-gz=zstd', '-gline-tables-only', '-g', '-g1', '-gdwarf-5'];
    const written = async (debug: string[]) => {
      const source = '/s/engine/src/a.cpp';
      const argv = ['c++', '-Wall', ...debug, '--gcc-install-dir=/g', '-c', source];
      const fx = await fixture({
        'b/compile_commands.json': JSON.stringify([
          { directory: '/b', file: source, arguments: argv },
        ]),
      });
      await writeTidyDatabase(`${fx.root}/b`, `${fx.root}/t`, '/s', ['engine/src/a.cpp']);
      const database = await Bun.file(`${fx.root}/t/compile_commands.json`).json();
      fx.dispose();
      return database;
    };
    const none = await written([]);
    expect(none[0].arguments).toContain('--gcc-install-dir=/g');
    expect(await written(flags)).toEqual(none);
  });
});

describe('the flags of a linted file the tree does not build', () => {
  const sources = [
    'engine/src/cli/answer.cpp',
    'engine/src/cli/verbs_bench.cpp',
    'engine/src/core/arena.cpp',
    'engine/src/core/once.cpp',
    'engine/src/mcp/tools/map.cpp',
    'engine/src/version.cpp',
    'graph-lite/bench/bench.cpp',
    'graph-lite/src/store.cpp',
    'tests/engine/core/abc_test.cpp',
  ];

  it('are those of its own name in its module, else of a source beside it', () => {
    for (const [file, from] of [
      ['engine/include/engine/core/once.hpp', 'engine/src/core/once.cpp'],
      ['engine/include/engine/core/handles.hpp', 'engine/src/core/arena.cpp'],
      // Beside it is a file of another target, which has no path to what this one includes.
      ['engine/src/cli/verbs.hpp', 'engine/src/cli/verbs_bench.cpp'],
      ['engine/src/mcp/tools/new.hpp', 'engine/src/mcp/tools/map.cpp'],
      ['engine/include/engine/version.h', 'engine/src/version.cpp'],
      ['engine/include/engine/nowhere/x.hpp', 'engine/src/version.cpp'],
      ['graph-lite/include/graph-lite/algo.h', 'graph-lite/src/store.cpp'],
      // Built in graph-lite's standalone tree only: a borrowed entry had no path to its header.
      ['graph-lite/tests/standalone_smoke_test.cpp', 'graph-lite/src/store.cpp'],
    ] as const)
      expect({ file, from: standIn(file, sources) }).toEqual({ file, from });
    // Of two targets in one directory, the one whose sources begin as it does.
    expect(
      standIn('engine/src/cli/doctor_rows.hpp', [
        'engine/src/cli/answer.cpp',
        'engine/src/cli/doctor_entries.cpp',
      ]),
    ).toBe('engine/src/cli/doctor_entries.cpp');
    // Of no subsystem that is built: a scratch file somebody left. It is linted by some flags,
    // where it stopped the lint of every other file.
    expect(standIn('notes/scratch.cpp', sources)).toBe('engine/src/version.cpp');
    expect(standIn('notes/scratch.cpp', [])).toBeUndefined();
  });

  const entry = (file: string, flags: string) => ({
    directory: '/s/b',
    file: `/s/${file}`,
    command: `c++ ${flags} -MD -MT ${file}.o -MF ${file}.d -o ${file}.o -c /s/${file}`,
  });
  const built = [entry('engine/src/core/arena.cpp', '-Iinc'), entry('engine/src/a.cpp', '-DA')];

  it('name the file and nothing its stand-in makes', () => {
    // A source keeps its own entry; one that has none (another OS's) gets one, as a header does.
    const files = ['engine/src/a.cpp', 'engine/src/core/x.hpp', 'engine/src/core/y_win.cpp'];
    expect(missingEntries(built, '/s', files)).toEqual([
      {
        directory: '/s/b',
        file: '/s/engine/src/core/x.hpp',
        arguments: ['c++', '-Iinc', '-x', 'c++-header', '/s/engine/src/core/x.hpp'],
      },
      {
        directory: '/s/b',
        file: '/s/engine/src/core/y_win.cpp',
        arguments: ['c++', '-Iinc', '/s/engine/src/core/y_win.cpp'],
      },
    ]);
    expect(() => missingEntries([], '/s', ['cli/x.hpp'])).toThrow(TidyDbError);
  });

  it('name one source, however its stand-in was named: a second one fails clang-tidy', () => {
    const relative = {
      directory: '/s/b',
      file: '/s/engine/src/a.cpp',
      command: 'c++ -Iinc -o a.o -c ../engine/src/a.cpp',
    };
    const [made] = missingEntries([relative], '/s', ['engine/src/x.hpp']);
    expect(made?.arguments).toEqual(['c++', '-Iinc', '-x', 'c++-header', '/s/engine/src/x.hpp']);
  });

  it('stay as they were when the change adds a source or a test: the cached verdict holds', () => {
    // Every header keyed on the whole database: one new test linted 385 of them again.
    const key = (database: CompileCommand[]) => {
      const file = 'engine/src/core/x.hpp';
      const all = [...database, ...missingEntries(database, '/s', [file])];
      return compileFlags(all, 'db')(`/s/${file}`);
    };
    const added = ['engine/src/core/aaa.cpp', 'tests/engine/core/x_test.cpp'];
    expect(key([...built, ...added.map((file) => entry(file, '-Iinc'))])).toBe(key(built));
    // Its own flags are what it keys on.
    expect(key([entry('engine/src/core/arena.cpp', '-Iother')])).not.toBe(key(built));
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
      await writeTidyDatabase(`${root}/b`, `${root}/b/tidy-db`, root, []);
      expect((await tidy(`${root}/b/tidy-db`)).code).toBe(0);
      const forgot = await tidy(`${root}/b/tidy-db`, 'forgot.cpp');
      expect(forgot.stdout + forgot.stderr).toContain("undeclared identifier 'ONE'");
    } finally {
      fx.dispose();
    }
  });
});
