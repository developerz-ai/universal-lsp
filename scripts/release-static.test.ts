import { describe, expect, it } from 'bun:test';
import { chmodSync, cpSync, existsSync, readFileSync, rmSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';
import { packed, tarOf } from './release/profile.ts';

/** What never ran is made small. */
const COLD = '-mllvm -pgo-cold-func-opt=optsize';
/** And no word of a function that changed (profile-fit.test.ts asks clang what it says without). */
const QUIET = '-mllvm -no-pgo-warn-mismatch';

const v = (name: string) => `$\{${name}}`;

/**
 * What cmake/ReleaseStatic.cmake makes of ULSP_PROFILE, in a tree with a profile for Linux and none
 * for Windows. No language is enabled: what it reads of the compiler is said here.
 */
async function configured(root: string, set: Record<string, string>) {
  cpSync(`${REPO_ROOT}/cmake/ReleaseStatic.cmake`, `${root}/cmake/ReleaseStatic.cmake`);
  await Bun.write(
    `${root}/cmake/profiles/linux.tar.zst`,
    packed('linux.profdata', new TextEncoder().encode(set.counts ?? 'counts')),
  );
  // A clang that is asked for one thing: whether it knows the option of LLVM's own.
  const compiler = `${root}/clang++`;
  await Bun.write(
    compiler,
    `#!/bin/sh\necho "$@" >> '${root}/asked'\n${set.refuses ? 'echo "Unknown command line argument \'$2\'" >&2; exit 1' : ''}\n`,
  );
  chmodSync(compiler, 0o755);
  const {
    counts: _,
    refuses: __,
    ...said
  } = {
    CMAKE_CXX_COMPILER: compiler,
    CMAKE_SYSTEM_NAME: 'Linux',
    CMAKE_SYSTEM_PROCESSOR: 'x86_64',
    CMAKE_CXX_COMPILER_ID: 'Clang',
    ...set,
  };
  await Bun.write(
    `${root}/CMakeLists.txt`,
    [
      'cmake_minimum_required(VERSION 3.24)',
      'project(probe LANGUAGES NONE)',
      ...Object.entries(said).map(([name, value]) => `set(${name} "${value}")`),
      'include(cmake/ReleaseStatic.cmake)',
      'get_directory_property(compiled COMPILE_OPTIONS)',
      'get_directory_property(linked LINK_OPTIONS)',
      `file(WRITE "${v('CMAKE_BINARY_DIR')}/out" "${v('compiled')}|${v('linked')}|${v('CMAKE_INTERPROCEDURAL_OPTIMIZATION')}")`,
      '',
    ].join('\n'),
  );
  const tree = `${root}/build`;
  rmSync(tree, { recursive: true, force: true });
  const options = ['-DULSP_RELEASE_STATIC=ON', '-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON'];
  const done = await run(['cmake', '-S', root, '-B', tree, ...options]);
  if (done.code !== 0) throw new Error(done.stderr.replace(/\s+/g, ' '));
  const [compiled = '', linked = '', lto] = (await Bun.file(`${tree}/out`).text()).split('|');
  const profile = /-fprofile-use=([^;]+)/.exec(compiled)?.[1];
  const cold = [COLD, QUIET].every((option) => compiled.includes(`SHELL:${option}`));
  // By that option, and by no group of warnings: another one of LLVM's would be off with it.
  expect(compiled).not.toContain('-Wno-');
  const counts = `${compiled};${linked}`.match(/-fprofile-generate/g)?.length;
  return { counts, profile, cold, lto };
}

describe('the profile of the release binary', () => {
  it('is that of its system, unpacked where its content names it', async () => {
    using scratch = scratchDir('ulsp-release-static-');
    const first = await configured(scratch.dir, {});
    expect(first).toMatchObject({ counts: undefined, cold: true, lto: 'ON' });
    expect(first.profile).toMatch(/\/build\/profile-[0-9a-f]{12}\/linux\.profdata$/);
    expect(await Bun.file(first.profile ?? '').text()).toBe('counts');
    // Ninja does not look into the file: by its name the objects are compiled again.
    expect((await configured(scratch.dir, { counts: 'others' })).profile).not.toBe(first.profile);
  });

  it('is written by a binary that both counts and links what counts', async () => {
    using scratch = scratchDir('ulsp-release-static-');
    expect(await configured(scratch.dir, { ULSP_PROFILE: 'generate' })).toEqual({
      counts: 2,
      profile: undefined,
      cold: false,
      lto: 'OFF',
    });
  });

  it('stops where the compiler does not know the option for what never ran, in its own words', async () => {
    using scratch = scratchDir('ulsp-release-static-');
    await expect(configured(scratch.dir, { refuses: 'yes' })).rejects.toThrow(
      /Unknown command line argument '-pgo-cold-func-opt=optsize'.* Fix: .*-DULSP_PROFILE=off/,
    );
    // Asked as each source is compiled with it, and never to link: lld does not know it.
    expect(await Bun.file(`${scratch.dir}/asked`).text()).toStartWith(`${COLD} ${QUIET} -c `);
  });

  it('is there or the build is red, unless somebody says that it goes without', async () => {
    using scratch = scratchDir('ulsp-release-static-');
    const windows = { CMAKE_SYSTEM_NAME: 'Windows' };
    await expect(configured(scratch.dir, windows)).rejects.toThrow(
      /There is no \S+windows\.tar\.zst\. Fix: bin\/dev profile-release/,
    );
    const gcc = { CMAKE_CXX_COMPILER_ID: 'GNU' };
    await expect(configured(scratch.dir, gcc)).rejects.toThrow(/for clang alone/);
    await expect(configured(scratch.dir, { ULSP_PROFILE: 'on' })).rejects.toThrow(/is 'on': say/);
    const none = { counts: undefined, profile: undefined, cold: false, lto: 'ON' };
    for (const system of [windows, gcc])
      expect(await configured(scratch.dir, { ...system, ULSP_PROFILE: 'off' })).toEqual(none);
    // A system that is not in the list has none, and that is no error.
    expect(await configured(scratch.dir, { CMAKE_SYSTEM_NAME: 'FreeBSD' })).toEqual(none);
  });

  it('is taken by no other tree: what is measured there is compared with itself', async () => {
    const { configurePresets } = (await Bun.file(`${REPO_ROOT}/CMakePresets.json`).json()) as {
      configurePresets: Array<{ name: string; cacheVariables?: Record<string, string> }>;
    };
    const released = configurePresets.filter(
      ({ cacheVariables = {} }) => 'ULSP_RELEASE_STATIC' in cacheVariables,
    );
    expect(released.map(({ name }) => name)).toEqual(['release-static']);
    expect(JSON.stringify(configurePresets)).not.toContain('ULSP_PROFILE');
  });

  it('holds the counts of its system and nothing else', () => {
    // As profile.ts packs it: `tar` would have put the name of who ran it into the header.
    for (const file of new Bun.Glob('*').scanSync(`${REPO_ROOT}/cmake/profiles`)) {
      const system = /^(linux|darwin|windows)\.tar\.zst$/.exec(file)?.[1];
      expect({ file, system: system !== undefined }).toEqual({ file, system: true });
      const tar = Bun.zstdDecompressSync(readFileSync(`${REPO_ROOT}/cmake/profiles/${file}`));
      const size = Number.parseInt(new TextDecoder().decode(tar.subarray(124, 135)), 8);
      const profile = new Uint8Array(tar.subarray(512, 512 + size));
      expect(Buffer.compare(tar, tarOf(`${system}.profdata`, profile))).toBe(0);
      // An indexed profile of LLVM begins so.
      expect(new TextDecoder('latin1').decode(profile.subarray(1, 7))).toBe('lprofi');
    }
    expect(existsSync(`${REPO_ROOT}/cmake/profiles/linux.tar.zst`)).toBe(true);
  });
});
