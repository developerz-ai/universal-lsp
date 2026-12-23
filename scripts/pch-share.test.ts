import { afterAll, beforeAll, describe, expect, it } from 'bun:test';
import {
  chmodSync,
  copyFileSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  realpathSync,
  rmSync,
  utimesSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';

/**
 * Agents work in ten worktrees that share one ccache. What a precompiled header's users are
 * filed under is cmake/ccache.sh's to say: the text and the flags the header was made of, not
 * its bytes, which GCC never writes twice the same. Too much in it and nothing is shared; too
 * little and an object built from one header is handed to a tree with another.
 */
let root = '';
beforeAll(() => {
  root = realpathSync(mkdtempSync(join(tmpdir(), 'ulsp-pch-share-')));
});
afterAll(() => rmSync(root, { recursive: true, force: true }));

/** The caller's environment without what would choose a launcher or a cache for the fixture. */
const environment = () =>
  Object.fromEntries(
    Object.entries(process.env).filter(([name]) => !/^(CCACHE_|CMAKE_|CXX)/.test(name)),
  );

describe('what cmake/ccache.sh files a precompiled header under', () => {
  const SCRIPT = join(REPO_ROOT, 'cmake/ccache.sh');

  /**
   * One compile of `<tree>/pch.hxx.gch` by a compiler that writes noise and names its headers as
   * GCC does: what the sum says after it, null for none. `during` runs while it compiles.
   */
  async function sum(
    tree: string,
    given: { header?: string; flags?: string[]; version?: string; during?: string } = {},
  ): Promise<string | null> {
    const at = join(root, tree);
    const { header = 'int one();', flags = [], version = '16.0.1', during = '' } = given;
    mkdirSync(join(at, 'include dir'), { recursive: true });
    await Bun.write(join(at, 'include dir/own.hpp'), header);
    // One of each tree's own directory, so that its path is no part of what is compared.
    const fake = join(root, 'fake');
    await Bun.write(join(fake, 'ccache'), '#!/bin/sh\n[ "$1" = --show-config ] || exec "$@"\n');
    await Bun.write(
      join(fake, 'c++'),
      `#!/bin/sh
[ "$1" = --version ] && exec echo "c++ $VERSION"
printf 'pch.hxx.gch: \\\\\\n %s \\\\\\n /dev/null\\n' "$(echo "$TREE" | sed 's/ /\\\\ /g')/include\\\\ dir/own.hpp" > pch.d
date +%N > pch.hxx.gch
# A compiler takes longer to start than a file's time is coarse.
sleep 0.05
eval "$DURING"
`,
    );
    for (const name of ['ccache', 'c++']) chmodSync(join(fake, name), 0o755);
    const compile = [
      `-ffile-prefix-map=${at}=.`,
      `-I${at}/include dir`,
      ...flags.map((flag) => flag.replaceAll('$TREE', at)),
      ...['-x', 'c++-header', '-MD', '-MF', 'pch.d', '-o', 'pch.hxx.gch', '-c', `${at}/pch.cxx`],
    ];
    const done = await run(['sh', SCRIPT, `${fake}/ccache`, `${fake}/c++`, ...compile], at, {
      ...environment(),
      CCACHE_BASEDIR: at,
      TREE: at,
      VERSION: version,
      DURING: during,
    });
    expect(done).toMatchObject({ code: 0, stderr: '' });
    return existsSync(join(at, 'pch.hxx.gch.sum'))
      ? readFileSync(join(at, 'pch.hxx.gch.sum'), 'utf8')
      : null;
  }

  it('is the same in another checkout, wherever that is, and in a rebuild', async () => {
    const first = await sum('one');
    expect(first).toContain('  ./include dir/own.hpp');
    expect(await sum('one')).toBe(first as string);
    expect(await sum('another one, longer')).toBe(first as string);
  });

  it('is another with a header, a flag or a compiler that is', async () => {
    const sums = [
      await sum('one'),
      await sum('one', { header: 'int two();' }),
      await sum('one', { flags: ['-O2'] }),
      await sum('one', { version: '16.0.2' }),
      // A path in a macro is text the header may hold: it is this tree's alone.
      await sum('one', { flags: ['-DFIXTURES="$TREE/tests"'] }),
      await sum('two', { flags: ['-DFIXTURES="$TREE/tests"'] }),
      await sum('two', { flags: ['-D', 'FIXTURES="$TREE/tests"'] }),
    ];
    expect(new Set(sums).size).toBe(sums.length);
    expect(sums).not.toContain(null);
  });

  // The compiler may have read the text before the save. The bytes are the key then, as they
  // are of nobody else's: a miss.
  it('is none when a header was saved as it was compiled, or is not there to be read', async () => {
    expect(await sum('saved')).not.toBeNull();
    expect(await sum('saved', { during: 'echo "int two();" > "$TREE/include dir/own.hpp"' })).toBe(
      null,
    );
    // A tool that gives the file its old time back does not hide it.
    const back = 'touch -t 202001010000 "$TREE/include dir/own.hpp"';
    expect(await sum('saved', { during: back })).toBeNull();
    expect(await sum('saved', { during: 'rm "$TREE/include dir/own.hpp"' })).toBeNull();
    expect(await sum('saved')).not.toBeNull();
  });
});

const tools = ['ccache', 'ninja', 'cmake'].every((tool) => Bun.which(tool) !== null);

describe.each(['g++', 'clang++'])('two checkouts that share a cache, with %s', (compiler) => {
  /** A checkout with one precompiled header, `include/own.hpp` through `include/inner.hpp`. */
  async function checkout(name: string, answer = 1, source = 'int f() { return answer(); }\n') {
    const at = join(root, compiler, name);
    mkdirSync(join(at, 'cmake'), { recursive: true });
    for (const file of ['cmake/BuildSpeed.cmake', 'cmake/ccache.sh'])
      copyFileSync(join(REPO_ROOT, file), join(at, file));
    await Bun.write(join(at, 'include/own.hpp'), '#pragma once\n#include "inner.hpp"\n');
    await Bun.write(
      join(at, 'include/inner.hpp'),
      `#pragma once\ninline int answer() { return ${answer}; }\n`,
    );
    await Bun.write(join(at, 'main.cpp'), source);
    await Bun.write(
      join(at, 'CMakeLists.txt'),
      [
        'cmake_minimum_required(VERSION 3.24)',
        'project(probe LANGUAGES CXX)',
        'include(cmake/BuildSpeed.cmake)',
        'add_library(probe OBJECT main.cpp)',
        'target_include_directories(probe PRIVATE include)',
        'ulsp_precompile(probe own.hpp)',
        '',
      ].join('\n'),
    );
    return at;
  }

  // What one tree has found out of the compiler no other asks again: it was most of the time.
  const works = ['-DCMAKE_CXX_COMPILER_WORKS=ON', '-DCMAKE_CXX_ABI_COMPILED=ON'];
  let known = works;

  /** What makes a build tree: a tree that is there already is built without it, as after any edit. */
  async function configure(at: string, tree: string, env: Record<string, string | undefined>) {
    const cxx = [`-DCMAKE_CXX_COMPILER=${compiler}`, '-DCMAKE_BUILD_TYPE=Debug', ...known];
    const configured = await run(
      ['cmake', '-G', 'Ninja', '-S', at, '-B', join(at, tree), ...cxx],
      undefined,
      env,
    );
    expect(configured).toMatchObject({ code: 0 });
    const cache = readFileSync(join(at, tree, 'CMakeCache.txt'), 'utf8');
    const probed = cache.matchAll(/^(ULSP_HAS_\w+):INTERNAL=(.*)$/gm);
    known = [...works, ...Array.from(probed, ([, name, value]) => `-D${name}=${value}`)];
  }

  /** Builds it, and how many of its compiles the cache answered and did not. */
  async function build(at: string, tree = 'build') {
    // What each compile was, a line a count: asking ccache for its sums costs a build's half.
    const log = join(at, 'ccache.log');
    const env = { ...environment(), CCACHE_DIR: join(at, '../ccache'), CCACHE_STATSLOG: log };
    if (!existsSync(join(at, tree, 'CMakeCache.txt'))) await configure(at, tree, env);
    rmSync(log, { force: true });
    const { code, stdout } = await run(['cmake', '--build', join(at, tree)], undefined, env);
    const counts = existsSync(log) ? readFileSync(log, 'utf8').split('\n') : [];
    const count = (name: string) => counts.filter((line) => line === name).length;
    return { code, stdout, hits: count('direct_cache_hit'), misses: count('cache_miss') };
  }

  const absent = !tools || Bun.which(compiler) === null;
  /** A checkout built with nothing in its cache, shared with those in the directory it is in. */
  async function builtFirst(name: string, answer = 1) {
    const at = await checkout(name, answer);
    expect(await build(at)).toMatchObject({ code: 0, hits: 0, misses: 2 });
    return at;
  }

  it.skipIf(absent)(
    'have one object where the header is one',
    async () => {
      await builtFirst('one/first');
      // Each makes the precompiled header for itself, and takes what was compiled with it.
      const second = await checkout('one/second one');
      expect(await build(second)).toMatchObject({ code: 0, hits: 1, misses: 1 });
    },
    60_000,
  );

  it.skipIf(absent)(
    'have their own where it is not',
    async () => {
      const at = await builtFirst('edited/a');
      // In the header the other one includes: no object of the old text.
      await checkout('edited/a', 2);
      expect(await build(at)).toMatchObject({ code: 0, hits: 0, misses: 1 });
      // And back: what is there already.
      await checkout('edited/a', 1);
      expect(await build(at)).toMatchObject({ code: 0, hits: 1, misses: 0 });
    },
    60_000,
  );

  it.skipIf(absent)(
    'say where an error in a header is in this checkout, not in the one that was first',
    async () => {
      const first = await builtFirst('wrong/first');
      const second = await checkout('wrong/second', 1, 'int f() { return answer(1); }\n');
      const failed = await build(second);
      expect(failed.code).not.toBe(0);
      expect(failed.stdout).toContain(join(second, 'include/inner.hpp'));
      expect(failed.stdout).not.toContain(first);
    },
    60_000,
  );

  it.skipIf(absent)(
    'lose nothing with a checkout that is gone',
    async () => {
      rmSync(await builtFirst('gone/first'), { recursive: true });
      const second = await checkout('gone/second');
      expect(await build(second)).toMatchObject({ code: 0, hits: 1, misses: 1 });
    },
    60_000,
  );

  it.skipIf(absent)(
    'lose nothing with a build tree that is gone',
    async () => {
      const at = await builtFirst('again/a');
      rmSync(join(at, 'build'), { recursive: true });
      // Its header saved again as it was: clang would refuse one that remembers the time.
      utimesSync(join(at, 'include/inner.hpp'), 1_700_000_000, 1_700_000_000);
      expect(await build(at)).toMatchObject({ code: 0, hits: 2, misses: 0 });
    },
    60_000,
  );

  it.skipIf(absent)(
    'compile in the next build tree what no cache has',
    async () => {
      const at = await builtFirst('moved/a');
      // Compiled, not taken: only then does the compiler read the header and refuse a gone tree's.
      rmSync(join(at, 'build'), { recursive: true });
      await checkout('moved/a', 1, 'int f() { return answer() + 1; }\n');
      expect(await build(at, 'build-2')).toMatchObject({ code: 0, hits: 0, misses: 2 });
    },
    60_000,
  );
});
