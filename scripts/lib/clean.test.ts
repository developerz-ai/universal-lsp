import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import {
  existsSync,
  mkdirSync,
  mkdtempSync,
  rmSync,
  symlinkSync,
  utimesSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import {
  buildTrees,
  CleanError,
  findStale,
  isBuildTree,
  removeBuildTree,
  strangers,
} from './clean.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

let base: string;
let mine: string;
let other: string;

const write = (path: string, text = 'x') => {
  mkdirSync(join(path, '..'), { recursive: true });
  writeFileSync(path, text);
};
const tree = (path: string) =>
  write(`${path}/CMakeCache.txt`, '# This is the CMakeCache file.\n# For build in directory: x\n');

/** Two checkouts side by side, each with a configured `dev` tree. */
beforeEach(() => {
  base = mkdtempSync(join(tmpdir(), 'ulsp-clean-'));
  mine = `${base}/mine`;
  other = `${base}/other`;
  for (const root of [mine, other]) tree(`${root}/build/dev`);
});
afterEach(() => rmSync(base, { recursive: true, force: true }));

describe('removeBuildTree', () => {
  it('removes one tree and reports an absent one', () => {
    expect(removeBuildTree(mine, 'dev', true)).toBe(true);
    expect(existsSync(`${mine}/build/dev`)).toBe(true);
    expect(removeBuildTree(mine, 'dev')).toBe(true);
    expect(existsSync(`${mine}/build/dev`)).toBe(false);
    expect(existsSync(`${mine}/build`)).toBe(true);
    expect(removeBuildTree(mine, 'dev')).toBe(false);
  });

  it("refuses a tree under a symlinked build/: it is another checkout's", () => {
    rmSync(`${mine}/build`, { recursive: true });
    symlinkSync(`${other}/build`, `${mine}/build`);
    expect(() => removeBuildTree(mine, 'dev')).toThrow(/build is a symlink to .*other/);
    expect(existsSync(`${other}/build/dev`)).toBe(true);
  });

  it('refuses a name that is a path', () => {
    // A preset is named in a file anyone can edit; its name is not a path.
    for (const name of ['../../other', '..', '.', 'dev/x', '', '..\\x'])
      expect(() => removeBuildTree(mine, name)).toThrow(CleanError);
    expect(existsSync(`${other}/build/dev`)).toBe(true);
    expect(existsSync(`${mine}/build/dev`)).toBe(true);
  });

  it('refuses what CMake did not make, whatever it is called', () => {
    write(`${mine}/build/notes/todo.md`);
    write(`${mine}/build/fake/CMakeCache.txt`, 'my own notes about the cache');
    write(`${mine}/build/file`);
    symlinkSync(`${other}/build/dev`, `${mine}/build/linked`);
    mkdirSync(`${mine}/build/empty`);
    for (const name of ['notes', 'fake', 'file', 'linked', 'empty']) {
      expect({ name, tree: isBuildTree(`${mine}/build/${name}`) }).toEqual({ name, tree: false });
      expect(() => removeBuildTree(mine, name)).toThrow(/holds no CMakeCache.txt that CMake wrote/);
      expect(existsSync(`${mine}/build/${name}`)).toBe(true);
    }
    expect(existsSync(`${other}/build/dev/CMakeCache.txt`)).toBe(true);
    expect(buildTrees(mine)).toEqual({
      trees: ['dev'],
      others: ['empty', 'fake', 'file', 'linked', 'notes'],
    });
  });
});

describe('strangers', () => {
  it('knows what ninja, CMake, CTest, CPM and this project write, and names the rest', () => {
    const dev = `${mine}/build/dev`;
    write(
      `${dev}/build.ninja`,
      'rule CXX\n  command = c++ $in\nbuild a/one.o | a/one$ two.d: CXX ../a/one.cpp\n' +
        'build lib/libx.so.1 lib/libx.so: LINK a/one.o\nbuild all: phony a/one.o\nbuild ../notes.md: phony\n',
    );
    const made = [
      ...['a/one.o', 'a/one two.d', 'lib/libx.so.1', '.ninja_log', '.ninja_deps'],
      ...['compile_commands.json', 'DartConfiguration.tcl', 'cpm-package-lock.cmake'],
      ...['cmake_install.cmake', 'a/cmake_install.cmake', 'tests/CTestTestfile.cmake'],
      ...['tests/x_test[1]_tests.cmake', 'tests/x_test[1]_include.cmake'],
      ...['tests/engine/x_test_labels.cmake', 'tests/engine/mcp/e2e/repo/README.md'],
      ...['a/CMakeFiles/a.dir/x.txt', 'Testing/Temporary/LastTest.log', '_deps/lua-src/lua.c'],
      ...['generated/scanner_prototypes/go.h', 'engine/generated/release_key.inc'],
      ...[
        'ulsp_relr_probe.cpp',
        'tests/.mold-ZfjtDq',
        'licenses/lua.txt',
        'vendor/asio_src.cpp',
        `tidy-cache/${'a1'.repeat(16)}.json`,
      ],
    ];
    for (const path of made) write(`${dev}/${path}`);
    symlinkSync('libx.so.1', `${dev}/lib/libx.so`);
    write(`${dev}/empty.md`, '');
    expect(strangers(dev)).toEqual([]);

    // `all` is an alias in build.ninja: a file of that name was not made by its rule.
    const kept = ['a/one.cpp', 'all', 'licenses/mine.md', 'plan.md', 'tidy-cache/why.json'];
    for (const path of kept) write(`${dev}/${path}`);
    symlinkSync(`${other}/build`, `${dev}/elsewhere`);
    expect(strangers(dev)).toEqual([...kept, 'elsewhere'].sort());
  });

  it('keep the tree they are in, dry run or not', () => {
    write(`${mine}/build/dev/plan.md`, 'the only copy');
    for (const dry of [true, false])
      expect(() => removeBuildTree(mine, 'dev', dry)).toThrow(/no build made: plan\.md/);
    expect(existsSync(`${mine}/build/dev/plan.md`)).toBe(true);
  });
});

describe('findStale', () => {
  const DAY = 24 * 3600;
  const age = (path: string, days: number) => {
    const at = Date.now() / 1000 - days * DAY - 60;
    utimesSync(path, at, at);
  };
  const stale = () =>
    findStale(mine).map(({ path, days }) => `${path.slice(base.length + 1)} ${days}`);

  it('finds a tree by its last build, not by its first configure', () => {
    age(`${mine}/build/dev/CMakeCache.txt`, 30);
    write(`${mine}/build/dev/.ninja_log`);
    expect(stale()).toEqual([]);
    age(`${mine}/build/dev/.ninja_log`, 8);
    expect(stale()).toEqual(['mine/build/dev 8']);
    age(`${mine}/build/dev/.ninja_log`, 6);
    expect(stale()).toEqual([]);
  });

  it('finds no tree under a symlinked build/', () => {
    age(`${other}/build/dev/CMakeCache.txt`, 30);
    rmSync(`${mine}/build`, { recursive: true });
    symlinkSync(`${other}/build`, `${mine}/build`);
    expect(stale()).toEqual([]);
  });

  it('finds old gate logs, and no other file beside them', () => {
    const log = '2026-12-01T10-11-12-345Z-4711.log';
    for (const name of [log, 'my-run.log', '2026-12-01T10-11-12-345Z-4711.log.keep']) {
      write(`${mine}/tmp/check/${name}`, 'full gate\n');
      age(`${mine}/tmp/check/${name}`, 9);
    }
    write(`${mine}/tmp/check/2026-12-12T10-11-12-345Z-4711.log`, 'full gate\n');
    // Its name, but not what bin/check writes.
    write(`${mine}/tmp/check/2026-12-01T10-11-12-345Z-4712.log`, 'my notes\n');
    age(`${mine}/tmp/check/2026-12-01T10-11-12-345Z-4712.log`, 9);
    expect(stale()).toEqual([`mine/tmp/check/${log} 9`]);
    rmSync(`${mine}/tmp/check`, { recursive: true });
    write(`${other}/logs/${log}`, 'full gate\n');
    age(`${other}/logs/${log}`, 9);
    symlinkSync(`${other}/logs`, `${mine}/tmp/check`);
    expect(stale()).toEqual([]);
  });
});
