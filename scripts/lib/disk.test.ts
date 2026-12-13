import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, mkdirSync, mkdtempSync, realpathSync, rmSync, utimesSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';

import { runOrThrow } from './cmd.ts';
import {
  buildHoldings,
  cacheHoldings,
  FREE_FLOOR,
  GIB,
  type Holding,
  leftovers,
  pressure,
  sizes,
  TREES_LIMIT,
  table,
} from './disk.ts';

setDefaultTimeout(60_000);

let base: string;
beforeEach(() => {
  base = realpathSync(mkdtempSync(join(tmpdir(), 'disk-test-')));
});
afterEach(() => rmSync(base, { recursive: true, force: true }));

async function write(path: string, text: string, daysOld = 0) {
  mkdirSync(dirname(path), { recursive: true });
  await Bun.write(path, text);
  const at = new Date(Date.now() - daysOld * 24 * 60 * 60 * 1000);
  utimesSync(path, at, at);
  utimesSync(dirname(path), at, at);
}

describe('bin/dev disk', () => {
  it('finds the build trees of every worktree, with the command that frees each', async () => {
    const root = `${base}/repo`;
    const other = `${base}/a b`;
    const git = (...args: string[]) =>
      runOrThrow(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', ...args], root);
    mkdirSync(root);
    await git('init', '-q');
    await git('commit', '-q', '--allow-empty', '-m', 'x');
    await git('worktree', 'add', '-q', '--detach', other);
    const cache = (dir: string) =>
      `# This is the CMakeCache file.\n# For build in directory: ${dir}\n`;
    await write(`${root}/build/dev/CMakeCache.txt`, cache(`${root}/build/dev`), 3);
    await write(`${root}/build/dev/big.o`, 'x'.repeat(300_000));
    await write(`${other}/build/asan/CMakeCache.txt`, cache(`${other}/build/asan`));
    await write(`${other}/build/notes/CMakeCache.txt`, 'mine');

    await write(`${other}/build/mine/CMakeCache.txt`, cache(`${other}/build/mine`));
    await write(`${root}/build/asan/CMakeCache.txt`, cache('/moved/build/asan'));
    await write(`${root}/build/.removing-tsan-7/CMakeCache.txt`, cache(`${root}/build/tsan`));
    // Each checkout has presets of its own, and a name may need quotes.
    await write(`${other}/build/a b/CMakeCache.txt`, cache(`${other}/build/a b`));
    await write(`${other}/build/--all/CMakeCache.txt`, cache(`${other}/build/--all`));
    for (const [checkout, names] of [
      [root, ['dev']],
      [other, ['asan', 'a b', '--all']],
    ] as const) {
      const configurePresets = names.map((name) => ({ name }));
      await write(`${checkout}/CMakePresets.json`, JSON.stringify({ configurePresets }));
    }

    const rows = await buildHoldings(root);
    expect(rows.map(({ path, free }) => ({ path, free }))).toEqual([
      { path: `${root}/build/dev`, free: 'bin/dev clean dev' },
      { path: `${root}/build/.removing-tsan-7`, free: 'look inside, then delete it yourself' },
      { path: `${root}/build/asan`, free: 'look inside, then delete it yourself' },
      { path: `${other}/build/--all`, free: 'look inside, then delete it yourself' },
      { path: `${other}/build/a b`, free: `cd '${other}' && bin/dev clean 'a b'` },
      { path: `${other}/build/asan`, free: `cd '${other}' && bin/dev clean asan` },
      { path: `${other}/build/mine`, free: 'look inside, then delete it yourself' },
    ]);

    await write(`${other}/CMakePresets.json`, JSON.stringify({ include: ['more.json'] }));
    const unnamed = (await buildHoldings(root)).filter(({ path }) => path.startsWith(other));
    expect(new Set(unnamed.map(({ free }) => free))).toEqual(
      new Set(['look inside, then delete it yourself']),
    );
    expect(rows[0]?.bytes).toBeGreaterThanOrEqual(300_000);
    expect(Math.round((Date.now() - (rows[0]?.used ?? 0)) / 86_400_000)).toBe(3);
  });

  it('names no command that deletes a temp directory: its name and age prove nothing', async () => {
    const now = Date.now();
    await write(`${base}/ulsp_test_Now_1/f`, 'x');
    await write(`${base}/ulsp_test_Old_2/f`, 'x', 2);
    await write(`${base}/ulsp_test_Old_3/f`, 'x', 2);
    await write(`${base}/ulsp-dev-x/f`, 'x', 2);
    await write(`${base}/somebody/f`, 'x', 2);
    await write(`${base}/ulsp-file`, 'x');
    const rows = await leftovers(base, now);
    expect(rows.map(({ path, free }) => [path, free])).toEqual([
      [`${base}: 1 ulsp directories used today`, 'tomorrow: a running test may own one'],
      [`${base}: 2 directories of killed tests`, 'look inside, then delete it yourself'],
      [`${base}/ulsp-dev-x`, 'look inside, then delete it yourself'],
    ]);
  });

  it("reads ccache's own count, and the dependency cache where it was moved to", async () => {
    await write(
      `${base}/bin/ccache`,
      `#!/bin/sh\ncase "$1" in --get-config) echo '${base}' ;; *) printf 'cache_size_kibibyte\\t2048\\nstats_updated_timestamp\\t1700000000\\n' ;; esac\n`,
    );
    chmodSync(`${base}/bin/ccache`, 0o755);
    await write(`${base}/cpm/lua/lua.c`, 'x');
    const env = { PATH: `${base}/bin:${process.env.PATH}`, CPM_SOURCE_CACHE: `${base}/cpm` };
    const rows = await cacheHoldings(env, base);
    expect(rows).toMatchObject([
      { path: base, bytes: 2048 * 1024, used: 1_700_000_000_000 },
      { path: `${base}/cpm`, free: expect.not.stringContaining('rm ') },
    ]);
    expect(await cacheHoldings({ PATH: '' }, base)).toEqual([]);
  });

  it('counts a directory that a running test deleted meanwhile as empty', async () => {
    await write(`${base}/kept/file`, 'x'.repeat(8192));
    const [kept, gone] = await sizes([`${base}/kept`, `${base}/gone`]);
    expect(kept).toBeGreaterThan(0);
    expect(gone).toBe(0);
  });

  it('warns past the limit and near a full disk, and only then', () => {
    expect(pressure(TREES_LIMIT, FREE_FLOOR)).toBeNull();
    expect(pressure(TREES_LIMIT + GIB, FREE_FLOOR)).toContain('build trees hold 61.0 GiB');
    expect(pressure(0, FREE_FLOOR - GIB)).toMatch(/only 29\.0 GiB free.*bin\/dev disk/);
  });

  it('prints the largest first, home as ~', () => {
    const row = (bytes: number, path: string): Holding => ({
      kind: 'build tree',
      path,
      bytes,
      used: 0,
      free: `cd ${path} && bin/dev clean dev`,
    });
    const lines = table([row(GIB, '/h/me/small'), row(9 * GIB, '/h/me/big')], 0, '/h/me').split(
      '\n',
    );
    expect(lines[1]).toMatch(/^9\.0 GiB {2}unknown {3}build tree {2}~\/big {4}cd \/h\/me\/big && /);
    expect(lines[2]).toContain('~/small');
    // The home directory inside a quoted path is part of that path.
    const quoted = "cd '/srv/x /h/me/y' && bin/dev clean dev";
    const odd = { ...row(GIB, '/srv/x /h/me/y'), free: quoted };
    expect(table([odd], 0, '/h/me')).toContain(`/srv/x /h/me/y  ${quoted}`);
  });
});
