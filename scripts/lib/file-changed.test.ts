import { afterEach, beforeEach, describe, expect, it } from 'bun:test';
import { mkdtemp, rm, utimes } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { fileChangedAt, standingAbove, startAfter } from './file-changed.ts';
import {
  compileDirectory,
  compileFlags,
  fileHasher,
  includeDirs,
  TidyCache,
} from './tidy-cache.ts';

let root: string;
beforeEach(async () => {
  root = await mkdtemp(join(tmpdir(), 'ulsp-file-changed-'));
});
afterEach(async () => {
  await rm(root, { recursive: true, force: true });
});

async function tree(files: Record<string, string>) {
  for (const [path, text] of Object.entries(files)) await Bun.write(join(root, path), text);
}

/**
 * A filesystem whose times the test sets. A real one cannot show a link whose
 * target keeps OLD times: utimes() itself makes the target's ctime new. Any
 * path not listed is a directory unchanged since long ago.
 */
type FakeNode = {
  at: number;
  ctime?: number;
  ino?: number;
  link?: string;
  gone?: boolean;
  swapped?: boolean;
};
const fakeFs = (nodes: Record<string, FakeNode>) => {
  const node = (path: string) => {
    const n = nodes[path] ?? { at: 1 };
    if (n.gone) throw Object.assign(new Error(`ENOENT ${path}`), { code: 'ENOENT' });
    return n;
  };
  return {
    lstat: async (path: string) => {
      const n = node(path);
      return {
        dev: 1,
        ino: n.ino ?? 0,
        mtimeMs: n.at,
        ctimeMs: n.ctime ?? n.at,
        isSymbolicLink: () => n.link !== undefined,
      };
    },
    // `swapped`: the link was replaced by a plain file between lstat and readlink.
    readlink: async (path: string) => {
      const n = node(path);
      if (n.swapped) throw Object.assign(new Error(`EINVAL ${path}`), { code: 'EINVAL' });
      return n.link as string;
    },
  };
};

describe('fileChangedAt', () => {
  it('a file: its own mtime and ctime', async () => {
    expect(await fileChangedAt('/r/inc/a.hpp', fakeFs({ '/r/inc/a.hpp': { at: 5 } }))).toBe(5);
  });

  it('a replacement that kept its old mtime (cp -p): only its ctime is new', async () => {
    const fs = fakeFs({ '/r/inc/a.hpp': { at: 5, ctime: 600 } });
    expect(await fileChangedAt('/r/inc/a.hpp', fs)).toBe(600);
  });

  it('a directory above the search roots that is still itself: what is written in it is not news', async () => {
    // Something writes to a home directory every few seconds.
    const roots = ['/home/u/repo', '/home/u/.cache/dep/include'];
    const before = await standingAbove(roots, fakeFs({ '/home/u': { at: 1, ino: 7 } }));
    const busy = { '/home/u': { at: 900, ino: 7 }, '/home/u/repo/a.hpp': { at: 5 } };
    expect(await fileChangedAt('/home/u/repo/a.hpp', fakeFs(busy), before)).toBe(5);
    // Another directory under its name is another tree.
    const moved = { ...busy, '/home/u': { at: 1, ctime: 900, ino: 8 } };
    expect(await fileChangedAt('/home/u/repo/a.hpp', fakeFs(moved), before)).toBe(900);
    // In a root, or below one, a new file may be the header an include now finds.
    for (const dir of ['/home/u/repo', '/home/u/repo/src', '/home/u/.cache/dep/include']) {
      const added = fakeFs({ [dir]: { at: 900 } });
      expect(await fileChangedAt(`${dir}/a.hpp`, added, before)).toBe(900);
    }
  });

  it('finds the search roots in the compile commands', () => {
    const command = 'c++ -Iinc -isystem "/my deps/x" -I /abs -iquote q -c a.cpp';
    expect(includeDirs([{ directory: '/b', file: 'a.cpp', command }])).toEqual([
      '/b/inc',
      '/my deps/x',
      '/abs',
      '/b/q',
    ]);
  });

  it('a link that stops being one mid-resolution: unresolved, never an error', async () => {
    // A clean lint must not turn into a crash because the tree moved under it.
    const fs = fakeFs({ '/r/inc/a.hpp': { at: 5, link: 'b.hpp', swapped: true } });
    expect(await fileChangedAt('/r/inc/a.hpp', fs)).toBeUndefined();
  });

  it('a symlink retargeted to an old file: the link itself changed', async () => {
    const fs = fakeFs({
      '/r/inc/a.hpp': { at: 500, link: 'other.hpp' },
      '/r/inc/other.hpp': { at: 5 },
    });
    expect(await fileChangedAt('/r/inc/a.hpp', fs)).toBe(500);
  });

  it('a parent directory link retargeted: the link above the header changed', async () => {
    const fs = fakeFs({
      '/r/inc': { at: 700, link: '/r/real' },
      '/r/real/a.hpp': { at: 5 },
    });
    expect(await fileChangedAt('/r/inc/a.hpp', fs)).toBe(700);
  });

  it('the middle link of a chain retargeted: every link traversed counts', async () => {
    // inc -> current -> v2; only `current` was retargeted (to v2, itself old).
    const fs = fakeFs({
      '/r/inc': { at: 1, link: 'current' },
      '/r/current': { at: 900, link: '/r/v2' },
      '/r/v2/a.hpp': { at: 5 },
    });
    expect(await fileChangedAt('/r/inc/a.hpp', fs)).toBe(900);
  });

  it('`..` after a symlink climbs from where the link led, not lexically', async () => {
    // a.hpp -> via/../a.hpp, via -> /r/real/sub: the header is /r/real/a.hpp,
    // not the /r/inc/a.hpp a lexical join would name.
    const fs = fakeFs({
      '/r/inc/a.hpp': { at: 1, link: 'via/../real.hpp' },
      '/r/inc/via': { at: 1, link: '/r/real/sub' },
      '/r/inc/real.hpp': { at: 2 },
      '/r/real/real.hpp': { at: 950 },
    });
    expect(await fileChangedAt('/r/inc/a.hpp', fs)).toBe(950);
  });

  it('on POSIX a backslash is part of a name, not a separator', async () => {
    const fs = fakeFs({
      '/r/inc/a\\b.hpp': { at: 7 },
      '/r/inc/a': { at: 1, gone: true },
    });
    expect(await fileChangedAt('/r/inc/a\\b.hpp', fs)).toBe(7);
  });

  it('a directory moved into place: its change time moved', async () => {
    const fs = fakeFs({ '/r/inc': { at: 800 }, '/r/inc/a.hpp': { at: 5 } });
    expect(await fileChangedAt('/r/inc/a.hpp', fs)).toBe(800);
  });

  it('is undefined for a path that is gone, a dangling link or a link loop', async () => {
    const gone = fakeFs({ '/r/a.hpp': { at: 1, gone: true } });
    expect(await fileChangedAt('/r/a.hpp', gone)).toBeUndefined();
    const dangling = fakeFs({
      '/r/a.hpp': { at: 1, link: 'b.hpp' },
      '/r/b.hpp': { at: 1, gone: true },
    });
    expect(await fileChangedAt('/r/a.hpp', dangling)).toBeUndefined();
    const loop = fakeFs({
      '/r/a.hpp': { at: 1, link: 'b.hpp' },
      '/r/b.hpp': { at: 1, link: 'a.hpp' },
    });
    expect(await fileChangedAt('/r/a.hpp', loop)).toBeUndefined();
  });

  it('reads the real filesystem by default: a replacement that kept its mtime (cp -p)', async () => {
    const hourAgo = new Date(Date.now() - 3_600_000);
    await tree({ 'inc/a.hpp': '#error replaced\n' });
    await utimes(join(root, 'inc/a.hpp'), hourAgo, hourAgo);
    expect(await fileChangedAt(join(root, 'inc/a.hpp'))).toBeGreaterThan(hourAgo.getTime() + 1000);
  });
});

describe('TidyCache over a moving tree', () => {
  const FILES = { 'src/a.cpp': '#include "a.hpp"\n', 'inc/a.hpp': 'int a;\n' };
  const DATABASE = () => [
    { directory: `${root}/build`, file: `${root}/src/a.cpp`, command: 'c++ -Iinc -c src/a.cpp' },
  ];
  const CLEAN = { stdout: '', stderr: '' };
  const listing = ['src/a.cpp', 'inc/a.hpp'];
  const cache = () =>
    new TidyCache({
      dir: join(root, 'cache'),
      root,
      config: 'config',
      rules: 'rules',
      flags: compileFlags(DATABASE(), 'db'),
      hash: fileHasher(),
      tree: listing,
      since: Date.now() + 60_000,
      inputs: [],
      directory: compileDirectory(DATABASE()),
    });

  it('stores nothing when a link in the chain to a header was retargeted mid-run', async () => {
    await tree(FILES);
    const fs = fakeFs({
      [join(root, 'inc')]: { at: 1, link: 'current' },
      [join(root, 'current')]: { at: 150, link: join(root, 'v2') },
    });
    const run = new TidyCache({
      dir: join(root, 'cache'),
      root,
      config: 'config',
      rules: 'rules',
      flags: compileFlags(DATABASE(), 'db'),
      hash: fileHasher(),
      tree: listing,
      since: 100,
      inputs: [],
      directory: compileDirectory(DATABASE()),
      changedAt: (path) => fileChangedAt(path, fs),
    });
    await run.store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
  });
});

describe('when a run begins', () => {
  it('is after its own last write, in the same millisecond too', async () => {
    // At a real clock: this was wrong in one of four rounds. As the driver asks: what others
    // write above the tree, in /tmp here, is no change to it.
    const standing = await standingAbove([root]);
    for (let round = 0; round < 100; round += 1) {
      await tree({ 'db/compile_commands.json': `[${round}]` });
      const path = join(root, 'db/compile_commands.json');
      const began = await startAfter(path);
      expect(await fileChangedAt(path, undefined, standing)).toBeLessThan(began);
    }
  });

  it('waits for the clock, and not for a time that another clock wrote', async () => {
    const begin = (written: number, ...ticks: number[]) =>
      startAfter(
        'a',
        () => ticks.shift() ?? Number.NaN,
        async () => written,
      );
    expect(await begin(5000.7, 4999, 5000, 5001)).toBe(5001);
    expect(await begin(5000.7, 5001)).toBe(5001);
    // An hour ahead: no run waits an hour for it. Its verdicts are then made again, as before.
    expect(await begin(3_605_000, 5000)).toBe(5000);
  });
});
