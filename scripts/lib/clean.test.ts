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

import { buildTrees, isBuildTree, treeUsed } from './build-trees.ts';
import {
  CleanError,
  checkLogs,
  daysSince,
  isGateLog,
  removeBuildTree,
  removeIfEmpty,
} from './clean.ts';
import { budgetLine } from './mem-budget.ts';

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
  it('removes a tree with everything in it, follows no link, and reports an absent one', () => {
    write(`${mine}/build/dev/notes/plan.md`);
    symlinkSync(`${other}/build`, `${mine}/build/dev/elsewhere`);
    expect(removeBuildTree(mine, 'dev', true)).toBe(true);
    expect(existsSync(`${mine}/build/dev`)).toBe(true);
    expect(removeBuildTree(mine, 'dev')).toBe(true);
    expect(existsSync(`${mine}/build/dev`)).toBe(false);
    expect(existsSync(`${mine}/build`)).toBe(true);
    expect(existsSync(`${other}/build/dev/CMakeCache.txt`)).toBe(true);
    expect(removeBuildTree(mine, 'dev')).toBe(false);
  });

  it('still knows the tree after a delete that failed half way', () => {
    if (process.getuid?.() === 0) return; // Nothing stops root.
    const dev = `${mine}/build/dev`;
    write(`${dev}/stuck/a.o`);
    chmodSync(`${dev}/stuck`, 0o500);
    try {
      expect(() => removeBuildTree(mine, 'dev')).toThrow();
    } finally {
      chmodSync(`${dev}/stuck`, 0o700);
    }
    expect(isBuildTree(dev)).toBe(true);
    expect(removeBuildTree(mine, 'dev')).toBe(true);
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

describe('what is stale', () => {
  const DAY = 24 * 3600;
  const age = (path: string, days: number) => {
    const at = Date.now() / 1000 - days * DAY - 60;
    utimesSync(path, at, at);
  };
  const stale = () =>
    buildTrees(mine).trees.filter((name) => daysSince(treeUsed(`${mine}/build/${name}`)) >= 7);

  it('finds a tree by its last build, not by its first configure', () => {
    age(`${mine}/build/dev/CMakeCache.txt`, 30);
    write(`${mine}/build/dev/.ninja_log`);
    expect(stale()).toEqual([]);
    age(`${mine}/build/dev/.ninja_log`, 8);
    expect(stale()).toEqual(['dev']);
    age(`${mine}/build/dev/.ninja_log`, 6);
    expect(stale()).toEqual([]);
  });

  it('knows a gate log by its name and first two lines, and follows no link to one', () => {
    const plan = { memoryMiB: 1536, source: 'cgroup cap' } as Parameters<typeof budgetLine>[0];
    const budget = `${budgetLine(plan, {})}\nbin/dev build\n`;
    const log = (n: number) => `${mine}/tmp/check/2026-12-01T10-11-12-345Z-${n}.log`;
    const real = [
      'full gate',
      'files: a.cpp b.cpp',
      'changed: 0 file(s) → no build',
      "full gate, from 'tests' on: 3 earlier step(s) NOT run",
    ];
    for (const [n, selection] of real.entries()) write(log(n), `${selection}\n${budget}`);
    const notes = [
      ...['', 'my notes\n', 'full gate\n', 'full gate failed again, see below\n'],
      ...['files: to look at\nmemory budget 12 GiB\n', `\nfull gate\n${budget}`],
      `files: ${'a'.repeat(1 << 17)}\n${budget}`, // It reads the start of a file, not all of it.
    ];
    for (const [n, text] of notes.entries()) write(log(10 + n), text);
    for (const name of ['my-run.log', '2026-12-01T10-11-12-345Z-4711.log.keep'])
      write(`${mine}/tmp/check/${name}`, `full gate\n${budget}`);
    expect(checkLogs(mine).filter(isGateLog)).toEqual(real.map((_, n) => log(n)));
    rmSync(`${mine}/tmp/check`, { recursive: true });
    write(`${other}/logs/2026-12-01T10-11-12-345Z-1.log`, `full gate\n${budget}`);
    symlinkSync(`${other}/logs`, `${mine}/tmp/check`);
    expect(checkLogs(mine)).toEqual([]);
  });
});
