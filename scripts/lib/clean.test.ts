import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import {
  chmodSync,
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

import { buildTrees, CleanError, findStale, isBuildTree, removeBuildTree } from './clean.ts';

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

describe('findStale', () => {
  const DAY = 24 * 3600;
  const age = (path: string, days: number) => {
    const at = Date.now() / 1000 - days * DAY - 60;
    utimesSync(path, at, at);
  };
  const temp = () => {
    mkdirSync(`${base}/tmp`, { recursive: true });
    return `${base}/tmp`;
  };
  const stale = () =>
    findStale(mine, temp()).map(({ path, days }) => `${path.slice(base.length + 1)} ${days}`);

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
      write(`${mine}/tmp/check/${name}`);
      age(`${mine}/tmp/check/${name}`, 9);
    }
    write(`${mine}/tmp/check/2026-12-12T10-11-12-345Z-4711.log`);
    expect(stale()).toEqual([`mine/tmp/check/${log} 9`]);
    rmSync(`${mine}/tmp/check`, { recursive: true });
    write(`${other}/logs/${log}`);
    age(`${other}/logs/${log}`, 9);
    symlinkSync(`${other}/logs`, `${mine}/tmp/check`);
    expect(stale()).toEqual([]);
  });

  it('finds the private directories of killed tests a day later, nothing else in /tmp', () => {
    const dir = (name: string, days: number, mode = 0o700) => {
      mkdirSync(`${temp()}/${name}`);
      write(`${temp()}/${name}/f`);
      age(`${temp()}/${name}/f`, days);
      chmodSync(`${temp()}/${name}`, mode);
      age(`${temp()}/${name}`, days);
    };
    dir('ulsp_test_Store_Adds_1234567', 2);
    dir('ulsp_test_StillRunning_1234567', 0);
    dir('ulsp_test_notes', 2); // No random suffix: no test made it.
    dir('ulsp_test_Shared_1234567', 2, 0o755);
    dir('another_test_1234567', 2);
    write(`${temp()}/ulsp_test_AFile_1234567`);
    age(`${temp()}/ulsp_test_AFile_1234567`, 2);
    symlinkSync(other, `${temp()}/ulsp_test_ALink_1234567`);
    // Old itself, but a test still writes into it.
    dir('ulsp_test_Busy_1234567', 2);
    write(`${temp()}/ulsp_test_Busy_1234567/f`, 'new');
    expect(stale()).toEqual(['tmp/ulsp_test_Store_Adds_1234567 2']);
  });
});
