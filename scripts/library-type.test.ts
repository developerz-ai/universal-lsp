import { describe, expect, it } from 'bun:test';
import { rmSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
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
  if (done.code !== 0) throw new Error(done.stdout + done.stderr);
  const [shared, noRelink, links = ''] = (await Bun.file(`${tree}/out`).text()).split('|');
  return {
    shared: shared === 'ON',
    noRelink: noRelink === 'ON',
    closed: links.includes('-z,defs'),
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
      });
      // The sanitizer's runtime is in the executable only.
      expect((await decide(scratch.dir, debug, '-DULSP_SANITIZE=address')).closed).toBe(false);
      expect((await decide(scratch.dir, debug, '-DBUILD_SHARED_LIBS=OFF')).shared).toBe(false);
    },
  );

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
});
