import { describe, expect, it } from 'bun:test';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';

const configure = (...defines: string[]) =>
  run(['cmake', ...defines.map((d) => `-D${d}`), '-P', `${REPO_ROOT}/cmake/TestRuntimePath.cmake`]);

describe('cmake/TestRuntimePath.cmake (#221)', () => {
  it('refuses each setting that strips the build-tree RPATH, by name', async () => {
    for (const setting of [
      'CMAKE_SKIP_RPATH',
      'CMAKE_SKIP_BUILD_RPATH',
      'CMAKE_BUILD_WITH_INSTALL_RPATH',
    ]) {
      const result = await configure('GRAPH_LITE_LIBRARY_TYPE=SHARED', `${setting}=ON`);
      expect(result.code).not.toBe(0);
      expect(result.stderr).toContain(`${setting}=ON leaves the test binaries no path`);
    }
  });

  it('accepts the default, and a static graph-lite, which needs no RPATH', async () => {
    expect((await configure('GRAPH_LITE_LIBRARY_TYPE=SHARED')).code).toBe(0);
    expect((await configure('GRAPH_LITE_LIBRARY_TYPE=STATIC', 'CMAKE_SKIP_RPATH=ON')).code).toBe(0);
  });

  it('accepts an install RPATH that reaches the library in the build tree', async () => {
    const set = ['GRAPH_LITE_LIBRARY_TYPE=SHARED', 'CMAKE_BUILD_WITH_INSTALL_RPATH=ON'];
    // `cmake -P` takes the directory it runs in for the build tree.
    const lib = `${process.cwd()}/graph-lite`;
    expect((await configure(...set, `CMAKE_INSTALL_RPATH=/x;${lib}`)).code).toBe(0);
    expect((await configure(...set, 'CMAKE_INSTALL_RPATH=/x')).code).not.toBe(0);
  });

  it('is included before any test is registered', async () => {
    const root = await Bun.file(`${REPO_ROOT}/CMakeLists.txt`).text();
    const at = root.indexOf('include(TestRuntimePath)');
    expect(at).toBeGreaterThan(root.indexOf('if(ULSP_BUILD_TESTS)'));
    expect(at).toBeLessThan(root.indexOf('add_subdirectory(tests)'));
  });
});
