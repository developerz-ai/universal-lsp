import { afterEach, beforeEach, describe, expect, it } from 'bun:test';
import { mkdtemp, readdir, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import {
  cacheConfig,
  compileFlags,
  fileHasher,
  splitIncludeTrace,
  TidyCache,
  TidyCacheError,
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
/** A cache over the temp tree, as one run of the driver builds it: one hasher per run. */
const cache = (config = 'config', database: unknown = DATABASE()) =>
  new TidyCache({
    dir: join(root, 'cache'),
    root,
    config,
    flags: compileFlags(database, 'compile_commands.json'),
    hash: fileHasher(),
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
  it('changes with the binary, any config file, and the extra arguments', () => {
    const base = cacheConfig('LLVM 18.1.3', { '.clang-tidy': 'Checks: a' }, []);
    expect(cacheConfig('LLVM 18.1.3', { '.clang-tidy': 'Checks: a' }, [])).toBe(base);
    expect(cacheConfig('LLVM 18.1.8', { '.clang-tidy': 'Checks: a' }, [])).not.toBe(base);
    expect(cacheConfig('LLVM 18.1.3', { '.clang-tidy': 'Checks: b' }, [])).not.toBe(base);
    expect(
      cacheConfig('LLVM 18.1.3', { '.clang-tidy': 'Checks: a', 'x/.clang-tidy': '' }, []),
    ).not.toBe(base);
    expect(cacheConfig('LLVM 18.1.3', { '.clang-tidy': 'Checks: a' }, ['-checks=-*'])).not.toBe(
      base,
    );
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
    await cache().store('src/a.cpp', ['inc/a.hpp'], CLEAN);
    await tree({ 'inc/a.hpp': 'int a; // edited\n' });
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();

    await cache().store('src/a.cpp', ['inc/a.hpp'], CLEAN);
    await tree({ 'src/a.cpp': '#include "a.hpp"\nint b;\n' });
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();

    await cache().store('src/a.cpp', ['inc/a.hpp'], CLEAN);
    await rm(join(root, 'inc/a.hpp'));
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
  });

  it('misses when the config or the compile flags changed', async () => {
    await tree(FILES);
    await cache().store('src/a.cpp', ['inc/a.hpp'], CLEAN);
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
    await cache().store('src/a.cpp', ['inc/a.hpp'], CLEAN);
    const [name] = await readdir(join(root, 'cache'));
    await Bun.write(join(root, 'cache', name as string), '{"truncated');
    await expect(cache().lookup('src/a.cpp')).rejects.toThrow(/is not JSON.*Fix: delete/s);
  });

  it('keepOnly leaves exactly the entries of the given files', async () => {
    await tree({ ...FILES, 'src/b.cpp': 'int b;\n' });
    await cache().store('src/a.cpp', ['inc/a.hpp'], CLEAN);
    await cache().store('src/b.cpp', [], CLEAN);
    await cache().keepOnly(['src/b.cpp']);
    expect(await cache().lookup('src/a.cpp')).toBeUndefined();
    expect(await cache().lookup('src/b.cpp')).toEqual(CLEAN);
    expect(await readdir(join(root, 'cache'))).toHaveLength(1);
  });

  it('keepOnly on a cache that does not exist yet is a no-op', async () => {
    await cache().keepOnly(['src/a.cpp']);
    expect(await Bun.file(join(root, 'cache')).exists()).toBe(false);
  });
});
