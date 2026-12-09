import { describe, expect, it } from 'bun:test';
import {
  chmodSync,
  existsSync,
  mkdtempSync,
  readFileSync,
  renameSync,
  rmSync,
  utimesSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';

/** A CMake variable reference, spelled so no linter reads it as a broken template. */
const v = (name: string) => `$\{${name}}`;

/** What the box running the tests happens to export is an input here, not a given. */
const INHERITED = ['CMAKE_C_COMPILER_LAUNCHER', 'CMAKE_CXX_COMPILER_LAUNCHER', 'LDFLAGS'];

/**
 * A throwaway project that includes cmake/BuildSpeed.cmake and writes down what
 * it settled on, configured with an environment of the fixture's own.
 */
async function fixture() {
  const root = mkdtempSync(join(tmpdir(), 'ulsp-build-speed-'));
  const ccache = `${root}/tools/ccache`;
  await Bun.write(
    `${root}/src/CMakeLists.txt`,
    [
      'cmake_minimum_required(VERSION 3.24)',
      'project(probe LANGUAGES C CXX)',
      `include("${REPO_ROOT}/cmake/BuildSpeed.cmake")`,
      `file(WRITE "${v('CMAKE_BINARY_DIR')}/launcher.txt" "${v('CMAKE_CXX_COMPILER_LAUNCHER')}")`,
      'get_directory_property(link_options LINK_OPTIONS)',
      `file(WRITE "${v('CMAKE_BINARY_DIR')}/link.txt" "${v('ULSP_LINKER')}|${v('link_options')}")`,
      '',
    ].join('\n'),
  );
  // CMake runs the launcher for real while it probes the compiler, so the
  // caller's one has to exist too — a name like `sccache` is not on every box.
  const other = `${root}/other/launcher`;
  for (const launcher of [ccache, other]) {
    await Bun.write(launcher, '#!/bin/sh\nexec "$@"\n');
    chmodSync(launcher, 0o755);
  }

  const env = Object.fromEntries(
    Object.entries(process.env).filter(([name]) => !INHERITED.includes(name)),
  );
  let trees = 0;
  /** Configure `dir` (a fresh tree when omitted) and return what the project wrote. */
  const configure = async (
    args: string[] = [],
    extraEnv: Record<string, string> = {},
    dir = `${root}/build-${trees++}`,
  ) => {
    const res = await run(
      ['cmake', '-S', `${root}/src`, '-B', dir, `-DCMAKE_PROGRAM_PATH=${root}/tools`, ...args],
      undefined,
      { ...env, ...extraEnv },
    );
    if (res.code !== 0) throw new Error(`cmake configure failed:\n${res.stdout}${res.stderr}`);
    const [linker, linkOptions] = readFileSync(`${dir}/link.txt`, 'utf8').split('|');
    return { launcher: readFileSync(`${dir}/launcher.txt`, 'utf8'), linker, linkOptions };
  };
  return { root, ccache, other, configure };
}

/**
 * cmake/BuildSpeed.cmake, configured for real. Its probes land in
 * CMakeCache.txt, and a cache is exactly where a wrong answer outlives the box
 * that produced it.
 */
describe('cmake/BuildSpeed.cmake', () => {
  it('re-probes ccache after the cached one is uninstalled, and keeps the header time checks', async () => {
    const { root, ccache, configure } = await fixture();
    try {
      const first = (await configure([], {}, `${root}/build`)).launcher;
      expect(first).toContain(ccache);
      // These two sloppiness flags let a header saved mid-compile poison the cache.
      expect(first).not.toContain('include_file_mtime');
      expect(first).not.toContain('include_file_ctime');

      rmSync(ccache);
      expect((await configure([], {}, `${root}/build`)).launcher).not.toContain(ccache);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  }, 120_000);

  it("the caller's compiler launcher wins — a cache variable, the environment, or none at all", async () => {
    const { root, ccache, other, configure } = await fixture();
    try {
      // Independent trees: configured side by side, each probes its compiler once.
      const [cached, environment, none, probed] = await Promise.all([
        configure([`-DCMAKE_CXX_COMPILER_LAUNCHER=${other}`]),
        configure([], { CMAKE_CXX_COMPILER_LAUNCHER: other }),
        // Set to nothing is a choice too: no launcher, not ccache.
        configure(['-DCMAKE_CXX_COMPILER_LAUNCHER=']),
        configure(),
      ]);
      expect(cached.launcher).toBe(other);
      expect(environment.launcher).toBe(other);
      expect(none.launcher).toBe('');
      expect(probed.launcher).toContain(ccache);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  }, 120_000);

  it("adds no linker flag when the caller's link flags already choose a linker", async () => {
    const { root, configure } = await fixture();
    try {
      // Link options follow CMAKE_*_LINKER_FLAGS on the command line and the last
      // -fuse-ld wins: adding one here would overrule the caller.
      // Independent trees: configured side by side, each probes its compiler once.
      const [probed, ...chosen] = await Promise.all([
        // Left alone it reports what it added, or `default` on a box with neither.
        configure(),
        configure(['-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=bfd']),
        configure(['-DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=bfd']),
        configure([], { LDFLAGS: '-fuse-ld=bfd' }),
        // Per-configuration flags come later still on the link line.
        configure(['-DCMAKE_BUILD_TYPE=Debug', '-DCMAKE_EXE_LINKER_FLAGS_DEBUG=-fuse-ld=bfd']),
        // A configuration of the caller's own naming is a configuration too.
        configure(['-DCMAKE_BUILD_TYPE=Debug2', '-DCMAKE_EXE_LINKER_FLAGS_DEBUG2=-fuse-ld=bfd']),
        configure([
          '-DCMAKE_BUILD_TYPE=Debug-ASan',
          '-DCMAKE_EXE_LINKER_FLAGS_DEBUG-ASAN=-fuse-ld=bfd',
        ]),
      ]);
      for (const tree of chosen) {
        expect(tree.linkOptions).toBe('');
        expect(tree.linker).toBe('caller');
      }
      expect(probed.linkOptions).toBe(
        probed.linker === 'default' ? '' : `-fuse-ld=${probed.linker}`,
      );
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  }, 120_000);
});

const clang = Bun.which('clang++-22') ?? Bun.which('clang++');
const ccache = Bun.which('ccache');
const ninja = Bun.which('ninja');

it.skipIf(!clang || !ccache || !ninja || process.platform !== 'linux')(
  'keeps PCH cache entries local to each build tree and shares normal objects',
  async () => {
    const root = mkdtempSync(join(tmpdir(), 'ulsp-pch-cache-'));
    try {
      const config = join(root, 'ccache.conf');
      await Bun.write(config, '');
      const env = {
        ...Object.fromEntries(
          Object.entries(process.env).filter(
            ([name]) => !INHERITED.includes(name) && !name.startsWith('CCACHE_'),
          ),
        ),
        CCACHE_CONFIGPATH: config,
        CCACHE_DIR: join(root, 'cache'),
      };
      const cmake = async (args: string[], log?: string) => {
        const res = await run(['cmake', ...args], undefined, { ...env, CCACHE_LOGFILE: log });
        if (res.code !== 0)
          throw new Error(`cmake ${args.join(' ')} failed:\n${res.stdout}${res.stderr}`);
      };
      const pch = 'CMakeFiles/prepared.dir/cmake_pch.hxx';
      const plain = 'CMakeFiles/plain.dir/plain.cpp.o';
      const first = join(root, 'first');
      const second = join(root, 'second');
      for (const tree of [first, second]) {
        await Bun.write(
          join(tree, 'CMakeLists.txt'),
          [
            'cmake_minimum_required(VERSION 3.24)',
            'project(probe LANGUAGES CXX)',
            `include("${REPO_ROOT}/cmake/BuildSpeed.cmake")`,
            'add_library(prepared STATIC used.cpp)',
            'target_precompile_headers(prepared PRIVATE <vector>)',
            'target_compile_options(prepared PRIVATE "SHELL:-Xclang -fno-pch-timestamp")',
            'if(COMMAND ulsp_use_cached_pch)',
            '  ulsp_use_cached_pch(prepared)',
            'endif()',
            'add_library(plain STATIC plain.cpp)',
            '',
          ].join('\n'),
        );
        await Bun.write(
          join(tree, 'used.cpp'),
          'int used() { return std::vector<int>{1}.front(); }\n',
        );
        await Bun.write(join(tree, 'plain.cpp'), 'int plain() { return 0; }\n');
        const build = join(tree, 'build');
        await cmake(['-S', tree, '-B', build, '-G', 'Ninja', `-DCMAKE_CXX_COMPILER=${clang}`]);
        // ccache hashes the PCH input timestamps. Match them to exercise
        // collisions even when the configure and build phases run slowly.
        const stamp = new Date('2020-01-01T00:00:00Z');
        for (const file of [pch, `${pch}.cxx`, 'ulsp-pch-cache-identity.hpp']) {
          const input = join(build, file);
          if (existsSync(input)) utimesSync(input, stamp, stamp);
        }
      }
      const buildOne = (tree: string, target: string, log?: string) =>
        cmake(['--build', join(tree, 'build'), '--target', target, '--parallel', '2'], log);
      await buildOne(first, `${pch}.pch`);
      await buildOne(first, plain);
      renameSync(first, join(root, 'parked'));

      await buildOne(second, 'prepared');
      const plainLog = join(root, 'plain.log');
      await buildOne(second, plain, plainLog);
      expect(readFileSync(plainLog, 'utf8')).toContain('Result: direct_cache_hit');

      rmSync(join(second, 'build', `${pch}.pch`));
      const pchLog = join(root, 'pch.log');
      await buildOne(second, `${pch}.pch`, pchLog);
      expect(readFileSync(pchLog, 'utf8')).toContain('Result: direct_cache_hit');
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  },
  120_000,
);
