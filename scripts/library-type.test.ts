import { describe, expect, it } from 'bun:test';
import { rmSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { REPO_ROOT, trackedFiles } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';

const v = (name: string) => `$\{${name}}`;

/**
 * What cmake/LibraryType.cmake decides for a tree configured with `args`. No language is
 * enabled: the decision needs no compiler, and probing one costs a second each.
 */
async function decide(root: string, ...args: string[]) {
  await Bun.write(
    `${root}/CMakeLists.txt`,
    [
      'cmake_minimum_required(VERSION 3.24)',
      'project(probe LANGUAGES NONE)',
      'set(ULSP_SANITIZE "OFF" CACHE STRING "")',
      `include("${REPO_ROOT}/cmake/LibraryType.cmake")`,
      'get_directory_property(links LINK_OPTIONS)',
      `file(WRITE "${v('CMAKE_BINARY_DIR')}/out" "${v('BUILD_SHARED_LIBS')}|${v('CMAKE_LINK_DEPENDS_NO_SHARED')}|${v('links')}")`,
      '',
    ].join('\n'),
  );
  const tree = `${root}/build`;
  rmSync(tree, { recursive: true, force: true });
  const done = await run(['cmake', '-S', root, '-B', tree, ...args]);
  if (done.code !== 0) throw new Error(done.stderr.replace(/\s+/g, ' '));
  const [shared, noRelink, links = ''] = (await Bun.file(`${tree}/out`).text()).split('|');
  return {
    shared: shared === 'ON',
    noRelink: noRelink === 'ON',
    closed: links.includes('-z,defs'),
    direct: links.includes('-Bsymbolic-functions'),
  };
}

describe('cmake/LibraryType.cmake', () => {
  const windows = process.platform === 'win32';

  it.skipIf(windows)(
    'shares the libraries of a Debug tree, and relinks no suite for them',
    async () => {
      using scratch = scratchDir('ulsp-library-type-');
      const debug = '-DCMAKE_BUILD_TYPE=Debug';
      expect(await decide(scratch.dir, debug)).toEqual({
        shared: true,
        noRelink: true,
        closed: process.platform === 'linux',
        direct: process.platform === 'linux',
      });
      // The sanitizer's runtime is in the executable only.
      const sanitized = await decide(scratch.dir, debug, '-DULSP_SANITIZE=address');
      expect(sanitized).toMatchObject({ closed: false, direct: process.platform === 'linux' });
      expect((await decide(scratch.dir, debug, '-DBUILD_SHARED_LIBS=OFF')).shared).toBe(false);
    },
  );

  it('links statically on Windows, and says so to who asks for shared', async () => {
    using scratch = scratchDir('ulsp-library-type-');
    const there = ['-DCMAKE_SYSTEM_NAME=Windows', '-DCMAKE_BUILD_TYPE=Debug'];
    expect(await decide(scratch.dir, ...there)).toMatchObject({ shared: false, closed: false });
    // A DLL exports what is annotated, and nothing here is.
    await expect(decide(scratch.dir, ...there, '-DBUILD_SHARED_LIBS=ON')).rejects.toThrow(
      'BUILD_SHARED_LIBS=ON: ulsp has no DLLs',
    );
  });

  it('links statically what ships and what is measured', async () => {
    using scratch = scratchDir('ulsp-library-type-');
    const presets = (await Bun.file(`${REPO_ROOT}/CMakePresets.json`).json()).configurePresets;
    type Preset = { name: string; inherits?: string; cacheVariables?: Record<string, string> };
    const typeOf = (name: string): string | undefined => {
      const preset = (presets as Preset[]).find((p) => p.name === name);
      return (
        preset?.cacheVariables?.CMAKE_BUILD_TYPE ?? (preset?.inherits && typeOf(preset.inherits))
      );
    };
    for (const name of ['release', 'release-static', 'bench', 'perf', 'fuzz'])
      expect([name, typeOf(name)]).not.toEqual([name, 'Debug']);
    for (const type of new Set(['release', 'release-static', 'fuzz'].map(typeOf)))
      expect((await decide(scratch.dir, `-DCMAKE_BUILD_TYPE=${type}`)).shared).toBe(false);
  });

  // A program is not linked again when a shared library it reads changes, so a rule that runs
  // it would keep what it made from the old one: an edited plugin.lua left the language table
  // as it was, in dev trees only. Such a rule names the libraries itself.
  it('makes a generated file again when a library its generator links changes', async () => {
    const files = (await trackedFiles()).filter((f) => /(?:^|\/)CMakeLists\.txt$|\.cmake$/.test(f));
    const calls: [name: string, args: string[]][] = [];
    for (const file of files) {
      const text = (await Bun.file(`${REPO_ROOT}/${file}`).text()).replace(/#.*$/gm, '');
      for (const [, name = '', body = ''] of text.matchAll(/\b(\w+)\(([^()]*)\)/g))
        calls.push([name, body.split(/\s+/).filter(Boolean)]);
    }
    const of = (name: string) => calls.filter(([n]) => n === name).map(([, args]) => args);
    const programs = new Set(of('add_executable').map(([target]) => target));
    const generators = of('add_custom_command')
      .map((args) => ({ args, program: args[args.indexOf('COMMAND') + 1] ?? '' }))
      .filter(({ program }) => programs.has(program));
    expect(generators.map(({ program }) => program)).toContain('ulsp_language_table');
    for (const { args, program } of generators) {
      const links = of('target_link_libraries')
        .filter(([target]) => target === program)
        .flat()
        .filter((lib) => /^(?:ulsp|vendor|graph-lite)::/.test(lib))
        .map((lib) => lib.replace('::', '_'));
      const depends = args.slice(args.indexOf('DEPENDS'));
      expect({ program, unnamed: links.filter((lib) => !depends.includes(lib)) }).toEqual({
        program,
        unnamed: [],
      });
    }
  });
});
