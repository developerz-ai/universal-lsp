import { afterEach, beforeEach, describe, expect, it } from 'bun:test';
import { readdir, rm, symlink, unlink } from 'node:fs/promises';
import { join } from 'node:path';
import { scratchDir } from './scratch.ts';
import {
  cacheConfig,
  compileDirectory,
  compileFlags,
  entriesInTree,
  fileHasher,
  likelyStale,
  RULE_FILES,
  splitIncludeTrace,
  TIDY_CACHE_DIR,
  TidyCache,
  TidyCacheError,
  treeLinks,
  treeRules,
} from './tidy-cache.ts';

let root: string;
beforeEach(async () => {
  root = scratchDir('ulsp-tidy-cache-').dir;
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
  rules = 'rules',
) =>
  new TidyCache({
    dir: join(root, 'cache'),
    root,
    config,
    rules,
    flags: compileFlags(database, 'compile_commands.json'),
    hash: fileHasher(),
    tree: listing,
    since,
    inputs: [],
    directory: compileDirectory(DATABASE()),
  });

describe('the rules every verdict was made by', () => {
  const files = {
    'CMakeLists.txt': 'project(x)\nadd_library(x a.cpp)\n',
    '.clang-tidy': 'Checks: a\n',
  };
  const rulesOf = (texts: Record<string, string>, machine = 'ubuntu26-1') =>
    treeRules(texts, machine);
  const changed = (path: string, text: string) => rulesOf({ ...files, [path]: text });

  it('change with the machine image, whose packages decide which clang-tidy it is', () => {
    // The plan runs where none is installed. One shard planned over verdicts that a new
    // clang-tidy then refused is the whole lint, 34 minutes, in a job stopped after 25.
    expect(rulesOf(files, 'ubuntu26-2')).not.toBe(rulesOf(files));
  });

  it('stay when a source is listed, and change with an option or a check', () => {
    expect(changed('CMakeLists.txt', 'project(x)\nadd_library(x a.cpp b.cpp)\n')).toBe(
      rulesOf(files),
    );
    const option = `${files['CMakeLists.txt']}add_compile_options(-O1)\n`;
    expect(changed('CMakeLists.txt', option)).not.toBe(rulesOf(files));
    expect(changed('.clang-tidy', 'Checks: b\n')).not.toBe(rulesOf(files));
  });

  it('stay when a release bumps the version: it says nothing of how the code is built', () => {
    // Read as a rule, every run after a release planned six shards and the wide split of every
    // suite, for 22 files to lint (#458's run, after 1.2.0).
    const at = (version: string, standard = '20') =>
      changed(
        'CMakeLists.txt',
        `project(\n    x\n    VERSION ${version} # x-release-please-version\n)\nset(STD ${standard})\n`,
      );
    expect(at('1.2.0')).toBe(at('1.10.0'));
    expect(at('1.2.0', '23')).not.toBe(at('1.2.0'));
  });

  it('are read from the build files, never from a suite of tests', () => {
    const rules = (path: string) => RULE_FILES.test(path);
    for (const path of [
      'CMakeLists.txt',
      'engine/CMakeLists.txt',
      'CMakePresets.json',
      'cmake/Grammars.cmake',
      'third_party/manifest.json',
      '.clang-tidy',
      'engine/.clang-tidy',
    ])
      expect({ path, rules: rules(path) }).toEqual({ path, rules: true });
    for (const path of ['tests/engine/CMakeLists.txt', 'engine/src/a.cpp', 'docs/CMakeLists.md'])
      expect({ path, rules: rules(path) }).toEqual({ path, rules: false });
  });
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

  it("exportTo copies the given files' entries out and leaves the cache whole", async () => {
    await tree({ ...FILES, 'src/b.cpp': 'int b;\n' });
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    await cache().store('src/b.cpp', [], CLEAN);
    await Bun.write(join(root, 'out/leftover.json'), '{}');
    expect(await cache().exportTo(['src/b.cpp', 'src/none.cpp'], join(root, 'out'))).toBe(1);
    expect(await readdir(join(root, 'out'))).toHaveLength(1);
    expect(await readdir(join(root, 'cache'))).toHaveLength(2);
  });

  it('likelyStale names the files with no entry or with an input that changed', async () => {
    await tree({ ...FILES, 'src/b.cpp': 'int b;\n', 'build/dev/made.inc': '1\n' });
    const stale = (rules = 'rules') =>
      likelyStale(join(root, 'cache'), root, ['src/a.cpp', 'src/b.cpp'], fileHasher(), rules);
    expect(await stale()).toEqual(['src/a.cpp', 'src/b.cpp']);
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    await cache().store('src/b.cpp', [join(root, 'build/dev/made.inc')], CLEAN);
    expect(await stale()).toEqual([]);
    // Before anything is configured, what the build generates is not there to compare.
    await rm(join(root, 'build'), { recursive: true });
    expect(await stale()).toEqual([]);
    // Built or checked by other rules than the entry was: nothing is expected of it.
    expect(await stale('other rules')).toEqual(['src/a.cpp', 'src/b.cpp']);
    await tree({ 'inc/a.hpp': 'int a; // edited\n' });
    expect(await stale()).toEqual(['src/a.cpp']);
    await rm(join(root, 'inc/a.hpp'));
    expect(await stale()).toEqual(['src/a.cpp']);
  });

  it('a verdict that holds under other rules is planned as one from then on', async () => {
    // A comment in cmake/Grammars.cmake: every flag is what it was, so every file is replayed,
    // and every later run still planned six shards for a full lint.
    await tree({ ...FILES, 'src/b.cpp': 'int b;\n' });
    const files = ['src/a.cpp', 'src/b.cpp'];
    const stale = (rules: string) =>
      likelyStale(join(root, 'cache'), root, files, fileHasher(), rules);
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    await cache().store('src/b.cpp', [], CLEAN);
    const later = cache('config', DATABASE(), undefined, 'reworded');
    expect(await later.lookup('src/a.cpp')).toEqual(CLEAN);
    expect(await stale('reworded')).toEqual(['src/b.cpp']);
    expect(await cache().lookup('src/a.cpp')).toEqual(CLEAN);
    // One that does not hold keeps the rules it was made by.
    const other = cache('other config', DATABASE(), undefined, 'reworded');
    expect(await other.lookup('src/b.cpp')).toBeUndefined();
    expect(await stale('reworded')).toEqual(['src/a.cpp', 'src/b.cpp']);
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
    // inc/other.hpp exists at the root: a root fallback would have stored it.
    await tree({ 'inc/other.hpp': 'int o;\n' });
    expect(await cache().store('inc/a.hpp', ['inc/other.hpp'], CLEAN)).toBe(false);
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
    expect(await run.staleHits(false)).toEqual([]);
    // The header was edited after its digest was memoised by the lookup above.
    changed['inc/a.hpp'] = 150;
    expect(await run.staleHits(false)).toEqual(['src/a.cpp']);
    expect(run.moved).toEqual([join(root, 'inc/a.hpp')]);
  });

  it('staleHits names every replayed file when the tree moved during the run', async () => {
    await tree(FILES);
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    const run = timed({ 'src/a.cpp': 50, 'inc/a.hpp': 50 });
    expect(await run.lookup('src/a.cpp')).toEqual(CLEAN);
    expect(await run.staleHits(true)).toEqual(['src/a.cpp']);
  });

  it('staleHits names every replayed file when a run-wide input moved', async () => {
    await tree({ ...FILES, '.clang-tidy': 'Checks: -*\n' });
    await cache().store('src/a.cpp', [join(root, 'inc/a.hpp')], CLEAN);
    const run = timed({ 'src/a.cpp': 50, 'inc/a.hpp': 50, '.clang-tidy': 150 }, ['.clang-tidy']);
    expect(await run.lookup('src/a.cpp')).toEqual(CLEAN);
    expect(await run.staleHits(false)).toEqual(['src/a.cpp']);
  });
});
