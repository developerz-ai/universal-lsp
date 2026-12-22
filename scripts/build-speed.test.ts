import { describe, expect, it } from 'bun:test';
import {
  chmodSync,
  copyFileSync,
  cpSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readdirSync,
  readFileSync,
  rmSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { basename, join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';

/** A CMake variable reference, spelled so no linter reads it as a broken template. */
const v = (name: string) => `$\{${name}}`;

/** What the box running the tests happens to export is an input here, not a given. */
const INHERITED = [
  'CMAKE_C_COMPILER_LAUNCHER',
  'CMAKE_CXX_COMPILER_LAUNCHER',
  'LDFLAGS',
  'ULSP_MEMORY_BUDGET_MIB',
];

/**
 * The cache entries a fresh tree starts from: who the compilers are, and what the machine's
 * `ULSP_HAS_*` try_compiles found. Detecting the compilers again in every tree is ~1 s of CPU
 * and none of it is under test. Everything else, including every entry CMake initializes from
 * the caller's flags or environment (LDFLAGS, the launcher), is left out: it is decided fresh
 * by each configure, as on a first run.
 */
const SEEDED =
  /^(CMAKE_(GENERATOR\w*|MAKE_PROGRAM|COMMAND|CPACK_COMMAND|CTEST_COMMAND|ROOT|EDIT_COMMAND|CACHE_\w+VERSION|PLATFORM_INFO_INITIALIZED|(C|CXX)_COMPILER(_AR|_RANLIB)?|AR|RANLIB|LINKER|NM|OBJCOPY|OBJDUMP|STRIP|ADDR2LINE|DLLTOOL|READELF|TAPI)|ULSP_HAS_\w+):/;

/** A configured tree's compiler files and its seed cache (SEEDED), probed once per file. */
interface Probed {
  compilers: string;
  cache: string;
}
let probed: Promise<Probed> | undefined;
const probeOnce = (): Promise<Probed> => {
  probed ??= (async () => {
    const { root, configure } = await fixture(null);
    const dir = `${root}/probe`;
    await configure([], {}, dir);
    const version = readdirSync(`${dir}/CMakeFiles`).find((name) => /^\d+\.\d+/.test(name));
    if (version === undefined) throw new Error(`no CMakeFiles/<version> in ${dir}`);
    const cache = readFileSync(`${dir}/CMakeCache.txt`, 'utf8')
      .split('\n')
      .filter((line) => SEEDED.test(line))
      .join('\n');
    // The probe tree is left for the process: every fresh tree copies from it.
    return { compilers: `${dir}/CMakeFiles/${version}`, cache: `${cache}\n` };
  })();
  return probed;
};

/**
 * A throwaway project that includes cmake/BuildSpeed.cmake and writes down what
 * it settled on, configured with an environment of the fixture's own. A fresh tree
 * starts from the machine's probe results (`probe`), unless it is the probe itself.
 */
async function fixture(probe: (() => Promise<Probed>) | null = probeOnce) {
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
      'get_directory_property(compile_options COMPILE_OPTIONS)',
      `file(WRITE "${v('CMAKE_BINARY_DIR')}/compile.txt" "${v('compile_options')}")`,
      'get_property(pools GLOBAL PROPERTY JOB_POOLS)',
      `file(WRITE "${v('CMAKE_BINARY_DIR')}/pools.txt" "${v('pools')}")`,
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
    if (probe !== null && !existsSync(`${dir}/CMakeCache.txt`)) {
      const { compilers, cache } = await probe();
      cpSync(compilers, `${dir}/CMakeFiles/${basename(compilers)}`, { recursive: true });
      await Bun.write(`${dir}/CMakeCache.txt`, cache);
    }
    const res = await run(
      ['cmake', '-S', `${root}/src`, '-B', dir, `-DCMAKE_PROGRAM_PATH=${root}/tools`, ...args],
      undefined,
      { ...env, ...extraEnv },
    );
    if (res.code !== 0) throw new Error(`cmake configure failed:\n${res.stdout}${res.stderr}`);
    const [linker, linkOptions] = readFileSync(`${dir}/link.txt`, 'utf8').split('|');
    return {
      launcher: readFileSync(`${dir}/launcher.txt`, 'utf8'),
      linker,
      linkOptions,
      compileOptions: readFileSync(`${dir}/compile.txt`, 'utf8'),
      pools: readFileSync(`${dir}/pools.txt`, 'utf8'),
    };
  };
  return { root, ccache, other, configure };
}

const tools = ['clang', 'clang++', 'ccache', 'ninja'];

/**
 * Agents work in worktrees that share one ccache and come and go. Built for real:
 * what clang writes into a precompiled header is not in any flag to read.
 */
describe.skipIf(tools.some((tool) => Bun.which(tool) === null))('a cached clang PCH', () => {
  it('does not outlive the build tree it was made in, in another checkout or in the same one', async () => {
    const root = mkdtempSync(join(tmpdir(), 'ulsp-pch-'));
    try {
      const build = async (checkout: string, tree = 'build', says = checkout) => {
        const at = `${root}/${checkout}`;
        mkdirSync(`${at}/cmake`, { recursive: true });
        for (const file of ['cmake/BuildSpeed.cmake', 'cmake/ccache-size.sh'])
          copyFileSync(`${REPO_ROOT}/${file}`, `${at}/${file}`);
        // A source of its own: an unchanged one is a hit too, and nothing reads the PCH.
        await Bun.write(`${at}/main.cpp`, `int main() { return sizeof("${says}") > 1 ? 0 : 1; }\n`);
        await Bun.write(
          `${at}/CMakeLists.txt`,
          [
            'cmake_minimum_required(VERSION 3.24)',
            'project(probe LANGUAGES CXX)',
            'include(cmake/BuildSpeed.cmake)',
            'add_executable(probe main.cpp)',
            'target_precompile_headers(probe PRIVATE <cstddef>)',
            'ulsp_cacheable_pch(probe)',
            '',
          ].join('\n'),
        );
        const env = Object.fromEntries(
          Object.entries(process.env).filter(([name]) => !INHERITED.includes(name)),
        );
        const compilers = ['-DCMAKE_CXX_COMPILER=clang++'];
        for (const command of [
          ['cmake', '-G', 'Ninja', '-S', at, '-B', `${at}/${tree}`, ...compilers],
          ['cmake', '--build', `${at}/${tree}`],
        ]) {
          const done = await run(command, undefined, { ...env, CCACHE_DIR: `${root}/ccache` });
          if (done.code !== 0)
            throw new Error(`${command.join(' ')}:\n${done.stdout}${done.stderr}`);
        }
      };
      await build('first');
      rmSync(`${root}/first`, { recursive: true });
      await build('second');
      rmSync(`${root}/second/build`, { recursive: true });
      await build('second', 'build-2', 'another tree');
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  }, 120_000);
});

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

  it('raises the cache size from the default nobody chose, and leaves a chosen one', async () => {
    const { root, ccache, configure } = await fixture();
    try {
      // What `ccache --show-config` prints: who set the value, then the value.
      const launcher = async (from: string) => {
        const says = `[ "$1" = --show-config ] && echo '${from} max_size = 5.0 GiB' && exit`;
        await Bun.write(ccache, `#!/bin/sh\n${says}\nexec "$@"\n`);
        return (await configure()).launcher;
      };
      const raises = 'cmake/ccache-size.sh';
      expect((await launcher('(default)')).split(';')[0]).toBe(`${REPO_ROOT}/${raises}`);
      expect(await launcher('(environment)')).not.toContain(raises);
      expect(await launcher('(/home/u/.config/ccache/ccache.conf)')).not.toContain(raises);
      // The build may be given what the configure was not: a size, or a cache that has one.
      const moves = ['CCACHE_DIR', 'CCACHE_CONFIGPATH', 'XDG_CONFIG_HOME'];
      const size = async (
        configured: Record<string, string>,
        built: Record<string, string>,
        from = '(default)',
      ) => {
        await launcher(from);
        const clean = Object.fromEntries(
          Object.entries(process.env).filter(([k]) => ![...moves, 'CCACHE_MAXSIZE'].includes(k)),
        );
        const at = [...moves, 'HOME'].map((k) => ({ ...clean, ...configured })[k] ?? '').join(':');
        const print = ['sh', '-c', `echo "${v('CCACHE_MAXSIZE-unset')} $1"`, '-', 'a b'];
        const command = [`${REPO_ROOT}/${raises}`, ccache, at, ...print];
        return (await run(command, undefined, { ...clean, ...built })).stdout.trim();
      };
      const there = { CCACHE_DIR: '/c' };
      expect(await size({}, {})).toBe('20G a b');
      expect(await size({}, { CCACHE_MAXSIZE: '2G' })).toBe('2G a b');
      expect(await size({}, there)).toBe('20G a b');
      expect(await size({}, there, '(/c/ccache.conf)')).toBe('unset a b');
      expect(await size(there, {}, '(/home/u/.config/ccache/ccache.conf)')).toBe('unset a b');
      // Nothing moved: the configure's answer holds, and ccache is not asked again.
      expect(await size(there, there, '(/c/ccache.conf)')).toBe('20G a b');
      const [, , where] = (await launcher('(default)')).split(';');
      expect(where?.endsWith(`:${process.env.HOME}`)).toBe(true);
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

  // Link options follow CMAKE_*_LINKER_FLAGS on the command line and the last -fuse-ld
  // wins: adding one here would overrule the caller. Independent trees: configured side by
  // side, each probes its compiler once. Two tests, as seven configures burn 6 s of CPU.
  it("adds no linker flag when the caller's link flags already choose a linker", async () => {
    const { root, configure } = await fixture();
    try {
      const [probed, ...chosen] = await Promise.all([
        // Left alone it reports what it added, or `default` on a box with neither.
        configure(),
        configure(['-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=bfd']),
        configure(['-DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=bfd']),
        configure([], { LDFLAGS: '-fuse-ld=bfd' }),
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

  it("adds no linker flag when the caller's per-configuration link flags choose one", async () => {
    const { root, configure } = await fixture();
    try {
      // Per-configuration flags come later still on the link line.
      const chosen = await Promise.all([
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
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  }, 120_000);

  it.skipIf(process.platform !== 'linux')(
    "keeps a Debug build's debug info out of the link, and a sanitized build's in it",
    async () => {
      const { root, configure } = await fixture();
      try {
        const [plain, sanitized] = await Promise.all([
          configure(['-DULSP_SANITIZE=OFF']),
          configure(['-DULSP_SANITIZE=address,undefined']),
        ]);
        expect(plain.compileOptions).toContain('$<$<CONFIG:Debug>:-gsplit-dwarf>');
        // Its reports read the line tables from the binary.
        expect(sanitized.compileOptions).not.toContain('-gsplit-dwarf');
      } finally {
        rmSync(root, { recursive: true, force: true });
      }
    },
    120_000,
  );

  it('sizes the link pool from the memory budget, and refuses one that is not a number', async () => {
    const { root, configure } = await fixture();
    try {
      const pool = async (mib: string) =>
        (await configure([], { ULSP_MEMORY_BUDGET_MIB: mib })).pools;
      expect(await Promise.all([pool('10240'), pool('2048')])).toEqual([
        'ulsp_link=5',
        'ulsp_link=1',
      ]);
      // No budget (a bare `cmake --preset`): the machine's RAM, as before.
      expect((await configure()).pools).toMatch(/^ulsp_link=[1-9]/);
      await expect(configure([], { ULSP_MEMORY_BUDGET_MIB: '8G' })).rejects.toThrow("is '8G'");
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  }, 120_000);
});
