import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import {
  cpSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  rmSync,
  symlinkSync,
  utimesSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { buildTrees, isBuildTree, treeUsed } from './build-trees.ts';
import {
  CleanError,
  checkLogs,
  daysSince,
  isGateLog,
  removeBuildTree,
  removeIfEmpty,
  sweep,
} from './clean.ts';
import { REPO_ROOT } from './git.ts';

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
    expect(removeBuildTree(mine, 'dev', true)).toEqual([]);
    expect(existsSync(`${mine}/build/dev`)).toBe(true);
    expect(removeBuildTree(mine, 'dev')).toEqual([]);
    expect(existsSync(`${mine}/build/dev`)).toBe(false);
    expect(existsSync(`${mine}/build`)).toBe(true);
    expect(removeBuildTree(mine, 'dev')).toBeNull();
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

describe('removeIfEmpty', () => {
  it('keeps what holds anything, and takes one that another cleanup removed as done', () => {
    removeIfEmpty(`${mine}/build`);
    expect(existsSync(`${mine}/build/dev/CMakeCache.txt`)).toBe(true);
    mkdirSync(`${base}/empty`);
    removeIfEmpty(`${base}/empty`);
    expect(existsSync(`${base}/empty`)).toBe(false);
    expect(() => removeIfEmpty(`${base}/empty`)).not.toThrow();
    expect(() => removeIfEmpty(`${mine}/build/dev/CMakeCache.txt`)).toThrow('ENOTDIR');
  });
});

describe('sweep', () => {
  it('deletes what ninja, CMake, CTest, CPM and this project write, and names the rest', () => {
    const dev = `${mine}/build/dev`;
    const outputs = ['a/one.o', 'a/one two.d', 'lib/libx.so.1', 'lib/libx.so', 'gone_test'];
    write(
      `${dev}/.ninja_log`,
      `# ninja log v5\n${outputs.map((path) => `1\t2\t${(Date.now() + 60_000) * 1e6}\t${path}\tabc\n`).join('')}`,
    );
    const made = [
      ...['a/one.o', 'a/one two.d', 'lib/libx.so.1', 'gone_test', 'build.ninja', '.ninja_deps'],
      ...['compile_commands.json', 'DartConfiguration.tcl', 'cpm-package-lock.cmake'],
      ...['cmake_install.cmake', 'a/cmake_install.cmake', 'tests/CTestTestfile.cmake'],
      ...['tests/x_test[1]_tests.cmake', 'tests/x_test[1]_include.cmake'],
      ...['tests/engine/x_test_labels.cmake', 'tests/engine/mcp/e2e/repo/pkg/store.py'],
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
    const note = 'the only copy';
    const kept = [
      ...['a/one.cpp', 'plan.md', 'licenses/mine.md', 'tidy-cache/why.json'],
      ...['Testing/plan.md', 'Testing/Temporary/why.txt', 'engine/generated/notes.md'],
      ...['generated/plan.md', 'tests/engine/mcp/e2e/repo/pkg/repro.py'],
      ...['notes/_deps/plan.md', 'notes/CMakeFiles/plan.md'],
    ];
    for (const path of kept) write(`${dev}/${path}`, note);
    symlinkSync(`${other}/build`, `${dev}/elsewhere`);

    expect(sweep(dev, true)).toEqual([...kept, 'elsewhere'].sort());
    expect(existsSync(`${dev}/a/one.o`)).toBe(true);
    expect(sweep(dev)).toEqual([...kept, 'elsewhere'].sort());
    for (const path of made)
      expect({ path, left: existsSync(`${dev}/${path}`) }).toEqual({ path, left: false });
    for (const path of kept) expect(readFileSync(`${dev}/${path}`, 'utf8')).toBe(note);
    expect(existsSync(`${other}/build/dev/CMakeCache.txt`)).toBe(true);
    expect(existsSync(`${dev}/lib`)).toBe(false);
  });

  it('keeps a file saved where ninja once made one, target gone or not', () => {
    const dev = `${mine}/build/dev`;
    const made = Date.now() - 60_000;
    write(
      `${dev}/.ninja_log`,
      `1\t2\t${made * 1e6}\told_test\tabc\n1\t2\t${made * 1e6}\tx.a\tabc\n`,
    );
    write(`${dev}/old_test`, 'my notes now');
    write(`${dev}/x.a`);
    utimesSync(`${dev}/x.a`, made / 1000, made / 1000);
    expect(sweep(dev)).toEqual(['old_test']);
    expect(readFileSync(`${dev}/old_test`, 'utf8')).toBe('my notes now');
  });

  it('knows every file of the fixture that the MCP end-to-end test copies', () => {
    const fixture = `${REPO_ROOT}/tests/engine/fixtures/polyglot`;
    cpSync(fixture, `${mine}/build/dev/tests/engine/mcp/e2e/repo`, { recursive: true });
    expect(sweep(`${mine}/build/dev`, true)).toEqual([]);
  });

  it('leaves nothing of a tree that holds only what a build made', () => {
    write(`${mine}/build/dev/a/cmake_install.cmake`);
    write(`${mine}/build/dev/a/CMakeFiles/a.dir/x.txt`);
    expect(sweep(`${mine}/build/dev`)).toEqual([]);
    expect(existsSync(`${mine}/build/dev`)).toBe(false);
  });
});

describe('what is stale', () => {
  const DAY = 24 * 3600;
  const age = (path: string, days: number) => {
    const at = Date.now() / 1000 - days * DAY - 60;
    utimesSync(path, at, at);
  };
  const stale = () => [
    ...buildTrees(mine).trees.filter((name) => daysSince(treeUsed(`${mine}/build/${name}`)) >= 7),
    ...checkLogs(mine)
      .filter(isGateLog)
      .map((path) => path.split('/').at(-1)),
  ];

  it('finds a tree by its last build, not by its first configure', () => {
    age(`${mine}/build/dev/CMakeCache.txt`, 30);
    write(`${mine}/build/dev/.ninja_log`);
    expect(stale()).toEqual([]);
    age(`${mine}/build/dev/.ninja_log`, 8);
    expect(stale()).toEqual(['dev']);
    age(`${mine}/build/dev/.ninja_log`, 6);
    expect(stale()).toEqual([]);
  });

  it('knows a gate log by what it holds, and follows no link to one', () => {
    const log = '2026-12-01T10-11-12-345Z-4711.log';
    for (const name of [log, 'my-run.log', '2026-12-01T10-11-12-345Z-4711.log.keep']) {
      write(`${mine}/tmp/check/${name}`, 'full gate\n');
      age(`${mine}/tmp/check/${name}`, 9);
    }
    write(`${mine}/tmp/check/2026-12-12T10-11-12-345Z-4711.log`, 'full gate\n');
    // Its name, but not what bin/check writes.
    write(`${mine}/tmp/check/2026-12-01T10-11-12-345Z-4712.log`, 'my notes\n');
    age(`${mine}/tmp/check/2026-12-01T10-11-12-345Z-4712.log`, 9);
    expect(stale()).toEqual([log, '2026-12-12T10-11-12-345Z-4711.log']);
    rmSync(`${mine}/tmp/check`, { recursive: true });
    write(`${other}/logs/${log}`, 'full gate\n');
    age(`${other}/logs/${log}`, 9);
    symlinkSync(`${other}/logs`, `${mine}/tmp/check`);
    expect(stale()).toEqual([]);
  });
});
