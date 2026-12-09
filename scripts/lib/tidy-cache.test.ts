import { afterEach, beforeEach, describe, expect, it } from 'bun:test';
import { mkdtemp, readdir, rm, symlink, unlink, utimes } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import {
  cacheConfig,
  compileDirectory,
  compileFlags,
  entriesInTree,
  fileChangedAt,
  fileHasher,
  splitIncludeTrace,
  TIDY_CACHE_DIR,
  TidyCache,
  TidyCacheError,
  treeLinks,
} from './tidy-cache.ts';

let root: string;
beforeEach(async () => {
  root = await mkdtemp(join(tmpdir(), 'ulsp-tidy-cache-'));
});
afterEach(async () => {
  await rm(root, { recursive: true, force: true });
});

const DATABASE = () => [
  { directory: `${root}/build`, file: `${root}/src/a.cpp`, command: 'c++ -Iinc -c src/a.cpp' },
  { directory: `${root}/build`, file: '../src/b.cpp', arguments: ['c++', '-c', '../src/b.cpp'] },
];
const CLEAN = {
  stdout: '1 warning generated.\nsrc/a.cpp:1:1: warning: x [modernize-x]',
  stderr: '',
};

async function tree(files: Record<string, string>) {
  for (const [path, text] of Object.entries(files)) await Bun.write(join(root, path), text);
}
/** The repo-relative files the driver lists; a shadowing header shows up here. */
let listing: string[];
beforeEach(() => {
  listing = ['src/a.cpp', 'src/b.cpp', 'inc/a.hpp'];
});
/** A cache over the temp tree, as one run of the driver builds it: one hasher per run. */
const cache = (
  config = 'config',
  database: unknown = DATABASE(),
  // The run began after every file the test wrote: nothing changed under it.
  since = Date.now() + 60_000,
) =>
  new TidyCache({
    dir: join(root, 'cache'),
    root,
    config,
    flags: compileFlags(database, 'compile_commands.json'),
    hash: fileHasher(),
    tree: listing,
    since,
    inputs: [],
    directory: compileDirectory(DATABASE()),
  });

describe('splitIncludeTrace', () => {
  it('takes the -H lines out of stderr and keeps everything else verbatim', () => {
    const stderr = [
      '. /repo/inc/a.hpp',
      '.. /usr/include/c++/13/vector',
      '... /usr/include/c++/13/bits/stl_vector.h',
      '. /repo/inc/a.hpp',
      '12 warnings generated.',
      '  ... a diagnostic continuation line is indented, not a trace line',
      'Suppressed 12 warnings (12 in non-user code).',
    ].join('\n');
    const { headers, rest } = splitIncludeTrace(stderr);
    expect(headers).toEqual([
      '/repo/inc/a.hpp',
      '/usr/include/c++/13/vector',
      '/usr/include/c++/13/bits/stl_vector.h',
    ]);
    expect(rest).toBe(
      [
        '12 warnings generated.',
        '  ... a diagnostic continuation line is indented, not a trace line',
        'Suppressed 12 warnings (12 in non-user code).',
      ].join('\n'),
    );
  });

  it('leaves stderr with no trace untouched', () => {
    expect(splitIncludeTrace('3 warnings generated.\n')).toEqual({
      headers: [],
      rest: '3 warnings generated.\n',
    });
  });
});

describe('compileFlags', () => {
  it('keys a translation unit on its own entry, wherever the path is relative to', () => {
    const flags = compileFlags(DATABASE(), 'db');
    expect(flags(`${root}/src/a.cpp`)).not.toBe(flags(`${root}/src/b.cpp`));
    const edited = DATABASE();
    (edited[0] as { command: string }).command = 'c++ -Iinc -DX -c src/a.cpp';
    expect(compileFlags(edited, 'db')(`${root}/src/a.cpp`)).not.toBe(flags(`${root}/src/a.cpp`));
    expect(compileFlags(edited, 'db')(`${root}/src/b.cpp`)).toBe(flags(`${root}/src/b.cpp`));
  });

  it('keys a translation unit on every command it has, so changing any one misses', () => {
    const twice = () => [
      ...DATABASE(),
      { directory: `${root}/build`, file: `${root}/src/a.cpp`, command: 'c++ -DTWO -c src/a.cpp' },
    ];
    const flags = compileFlags(twice(), 'db')(`${root}/src/a.cpp`);
    const edited = twice();
    (edited[0] as { command: string }).command = 'c++ -Iinc -DX -c src/a.cpp';
    expect(compileFlags(edited, 'db')(`${root}/src/a.cpp`)).not.toBe(flags);
    expect(compileFlags(DATABASE(), 'db')(`${root}/src/a.cpp`)).not.toBe(flags);
  });

  it('keys a file outside the database (a header) on the whole database', () => {
    const flags = compileFlags(DATABASE(), 'db');
    expect(flags(`${root}/inc/a.hpp`)).toBe(flags(`${root}/inc/b.hpp`));
    // clang-tidy borrows a header's flags from a file it picks: any entry can be the one.
    const grown = [...DATABASE(), { directory: root, file: 'tests/t.cpp', command: 'c++ t.cpp' }];
    expect(compileFlags(grown, 'db')(`${root}/inc/a.hpp`)).not.toBe(flags(`${root}/inc/a.hpp`));
    // Entry order is not an input.
    expect(compileFlags(DATABASE().reverse(), 'db')(`${root}/inc/a.hpp`)).toBe(
      flags(`${root}/inc/a.hpp`),
    );
  });

  it('refuses a database it cannot key on', () => {
    expect(() => compileFlags({}, 'db.json')).toThrow(TidyCacheError);
    expect(() => compileFlags([], 'db.json')).toThrow('db.json: expected a non-empty array');
    expect(() => compileFlags([{ file: 'a.cpp' }], 'db.json')).toThrow("no 'directory'");
  });
});

describe('cacheConfig', () => {
  it("changes with the binary, any config file and the tree's links", () => {
    const config = (version: string, files: Record<string, string>, links = 'L') =>
      cacheConfig(version, files, links);
    const base = config('LLVM 18.1.3', { '.clang-tidy': 'Checks: a' });
    expect(config('LLVM 18.1.3', { '.clang-tidy': 'Checks: a' })).toBe(base);
    expect(config('LLVM 18.1.8', { '.clang-tidy': 'Checks: a' })).not.toBe(base);
    expect(config('LLVM 18.1.3', { '.clang-tidy': 'Checks: b' })).not.toBe(base);
    expect(config('LLVM 18.1.3', { '.clang-tidy': 'Checks: a', 'x/.clang-tidy': '' })).not.toBe(
      base,
    );
    expect(config('LLVM 18.1.3', { '.clang-tidy': 'Checks: a' }, 'M')).not.toBe(base);
  });
});

describe('treeLinks', () => {
  it('changes when a link in the tree is retargeted, not when a plain file appears', async () => {
    await tree({ 'v1/a.hpp': '1', 'v2/a.hpp': '2' });
    await symlink('v1', join(root, 'inc'));
    const listing = ['v1/a.hpp', 'v2/a.hpp', 'inc'];
    const before = await treeLinks(root, listing);
    await tree({ 'v1/b.hpp': 'b' });
    expect(await treeLinks(root, [...listing, 'v1/b.hpp'])).toBe(before);
    await unlink(join(root, 'inc'));
    await symlink('v2', join(root, 'inc'));
    expect(await treeLinks(root, listing)).not.toBe(before);
  });
});

describe('compileDirectory', () => {
  it("is a translation unit's one directory, and nothing for a header or a disagreement", () => {
    const dir = compileDirectory(DATABASE());
    expect(dir(`${root}/src/a.cpp`)).toBe(`${root}/build`);
    expect(dir(`${root}/inc/a.hpp`)).toBeUndefined();
    const twice = compileDirectory([
      ...DATABASE(),
      { directory: `${root}/other`, file: `${root}/src/a.cpp`, command: 'c++ -c src/a.cpp' },
    ]);
    expect(twice(`${root}/src/a.cpp`)).toBeUndefined();
  });
});

describe('entriesInTree', () => {
  it('finds cache entries a commit put in the tree: they would be a verdict nobody ran', () => {
    expect(entriesInTree(['src/a.cpp', 'build/devx/y.json'])).toEqual([]);
    expect(entriesInTree(['src/a.cpp', `${TIDY_CACHE_DIR}/0123.json`])).toEqual([
      `${TIDY_CACHE_DIR}/0123.json`,
    ]);
    // A tracked symlink at the directory, or at any directory above it, points
    // the cache wherever the commit likes.
    for (const link of [TIDY_CACHE_DIR, 'build/dev', 'build']) {
      expect(entriesInTree(['src/a.cpp', link])).toEqual([link]);
    }
  });
});

/**
 * A filesystem whose times the test sets. A real one cannot show a link whose
 * target keeps OLD times: utimes() itself makes the target's ctime new. Any
 * path not listed is a directory unchanged since long ago.
 */
type FakeNode = { at: number; ctime?: number; link?: string; gone?: boolean; swapped?: boolean };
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

describe('TidyCache', () => {
  const FILES = { 'src/a.cpp': '#include "a.hpp"\n', 'inc/a.hpp': 'int a;\n' };

  it('misses on an empty cache, then replays a stored clean result', async () => {
    await tree(FILES);
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    expect(await cache().lookup('src/a.cpp')).toEqual(CLEAN);
    // Keyed by file: another file's entry is not this one's.
    expect(await cache().lookup('src/b.cpp')).toBeUndefined();
  });

  it('misses when the file, any header it opened, or a header it had is gone', async () => {
    await tree(FILES);
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    await tree({ 'inc/a.hpp': 'int a; // edited\n' });
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();

    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    await tree({ 'src/a.cpp': '#include "a.hpp"\nint b;\n' });
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();

    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    await rm(join(root, 'inc/a.hpp'));
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
  });

  it('misses when the config or the compile flags changed', async () => {
    await tree(FILES);
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    expect(await cache('another clang-tidy').lookup('src/a.cpp')).toBeUndefined();
    const edited = DATABASE();
    (edited[0] as { command: string }).command = 'c++ -O2 -c src/a.cpp';
    expect(await cache('config', edited).lookup('src/a.cpp')).toBeUndefined();
    expect(await cache().lookup('src/a.cpp')).toEqual(CLEAN);
  });

  it('stores nothing when a header vanished during the run', async () => {
    await tree(FILES);
    await cache().store('src/a.cpp', ['inc/gone.hpp'], CLEAN);
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
  });

  it('fails loudly on an entry it cannot read, naming the fix', async () => {
    await tree(FILES);
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    const [name] = await readdir(join(root, 'cache'));
    await Bun.write(join(root, 'cache', name as string), '{"truncated');
    await expect(cache().lookup('src/a.cpp')).rejects.toThrow(/is not JSON.*Fix: delete/s);
  });

  it('misses when a new header can shadow one it opened: same name, anywhere in the tree', async () => {
    // `#include "a.hpp"` resolved to inc/a.hpp through -Iinc; a.hpp beside the
    // source would now win the search, and no digest of what was read changed.
    await tree(FILES);
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    expect(await cache().lookup('src/a.cpp')).toEqual(CLEAN);
    listing = [...listing, 'src/a.hpp'];
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
    // An unrelated new header leaves it alone.
    listing = ['src/a.cpp', 'src/b.cpp', 'inc/a.hpp', 'inc/other.hpp'];
    expect(await cache().lookup('src/a.cpp')).toEqual(CLEAN);
  });

  /** A run that began at t=100, over files whose change times the test sets. */
  const timed = (changed: Record<string, number>, inputs: string[] = []) =>
    new TidyCache({
      dir: join(root, 'cache'),
      root,
      config: 'config',
      flags: compileFlags(DATABASE(), 'db'),
      hash: fileHasher(),
      tree: listing,
      since: 100,
      inputs: inputs.map((p) => join(root, p)),
      directory: compileDirectory(DATABASE()),
      changedAt: async (path) => changed[path.slice(root.length + 1)],
    });

  it('stores a run whose inputs all changed before it began', async () => {
    await tree(FILES);
    await timed({ 'src/a.cpp': 50, 'inc/a.hpp': 99 }).store(
      'src/a.cpp',
      [join(root, 'inc/a.hpp')],
      CLEAN,
    );
    expect(await cache().lookup('src/a.cpp')).toEqual(CLEAN);
  });

  it('stores nothing when only a header changed after the run began', async () => {
    // The verdict is for whatever clang-tidy read; a later edit would be
    // recorded under a digest of text it never saw.
    await tree(FILES);
    await timed({ 'src/a.cpp': 50, 'inc/a.hpp': 100 }).store(
      'src/a.cpp',
      [join(root, 'inc/a.hpp')],
      CLEAN,
    );
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
  });

  it('stores nothing when an input is gone', async () => {
    await tree(FILES);
    await timed({ 'src/a.cpp': 50 }).store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
  });

  it('stores nothing when a run-wide input (a config, the database) changed after it began', async () => {
    await tree({ ...FILES, '.clang-tidy': 'Checks: -*\n' });
    const changed = { 'src/a.cpp': 50, 'inc/a.hpp': 50, '.clang-tidy': 120 };
    await timed(changed, ['.clang-tidy']).store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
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

  it("exportTo copies the given files' entries out and leaves the cache whole", async () => {
    await tree({ ...FILES, 'src/b.cpp': 'int b;\n' });
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    await cache().store('src/b.cpp', [], CLEAN);
    await Bun.write(join(root, 'out/leftover.json'), '{}');
    expect(await cache().exportTo(['src/b.cpp', 'src/none.cpp'], join(root, 'out'))).toBe(1);
    expect(await readdir(join(root, 'out'))).toHaveLength(1);
    expect(await readdir(join(root, 'cache'))).toHaveLength(2);
  });

  it('resolves a relative trace path where the file compiles, or stores nothing', async () => {
    // -Iinc in build/: clang prints `inc/a.hpp`, which is build/inc/a.hpp.
    await tree({ ...FILES, 'build/inc/a.hpp': 'int real;\n' });
    await cache().store('src/a.cpp', ['inc/a.hpp'], CLEAN);
    expect(await cache().lookup('src/a.cpp')).toEqual(CLEAN);
    await tree({ 'inc/a.hpp': 'int a; // the checkout copy, never read\n' });
    expect(await cache().lookup('src/a.cpp')).toEqual(CLEAN);
    await tree({ 'build/inc/a.hpp': '#error edited\n' });
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
    // A header compiles under a stand-in's flags: no one directory to resolve in.
    await cache().store('inc/a.hpp', ['inc/other.hpp'], CLEAN);
    expect(await cache().lookup('inc/a.hpp')).toBeUndefined();
  });

  it('staleHits names every replayed file one of whose inputs moved during the run', async () => {
    await tree({ ...FILES, 'src/b.cpp': 'int b;\n' });
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    await cache().store('src/b.cpp', [], CLEAN);
    const changed: Record<string, number> = { 'src/a.cpp': 50, 'inc/a.hpp': 50, 'src/b.cpp': 50 };
    const run = timed(changed);
    expect(await run.lookup('src/a.cpp')).toEqual(CLEAN);
    expect(await run.lookup('src/b.cpp')).toEqual(CLEAN);
    expect(await run.staleHits()).toEqual([]);
    // The header was edited after its digest was memoised by the lookup above.
    changed['inc/a.hpp'] = 150;
    expect(await run.staleHits()).toEqual(['src/a.cpp']);
  });

  it('staleHits names every replayed file when a run-wide input moved', async () => {
    await tree({ ...FILES, '.clang-tidy': 'Checks: -*\n' });
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    const run = timed({ 'src/a.cpp': 50, 'inc/a.hpp': 50, '.clang-tidy': 150 }, ['.clang-tidy']);
    expect(await run.lookup('src/a.cpp')).toEqual(CLEAN);
    expect(await run.staleHits()).toEqual(['src/a.cpp']);
  });
});
