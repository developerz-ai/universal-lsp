import { describe, expect, it } from 'bun:test';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';

const configure = (...defines: string[]) =>
  run(['cmake', ...defines.map((d) => `-D${d}`), '-P', `${REPO_ROOT}/cmake/TestRuntimePath.cmake`]);

describe('cmake/TestRuntimePath.cmake (#221)', () => {
  it('warns of each setting that can strip the build-tree RPATH, by name', async () => {
    for (const setting of [
      'CMAKE_SKIP_RPATH',
      'CMAKE_SKIP_BUILD_RPATH',
      'CMAKE_BUILD_WITH_INSTALL_RPATH',
    ]) {
      const result = await configure('GRAPH_LITE_LIBRARY_TYPE=SHARED', `${setting}=ON`);
      expect(result.code).toBe(0);
      expect(result.stderr).toContain(`${setting}=ON may leave the test binaries no path`);
    }
  });

  it('is silent by default, and for a static graph-lite, which needs no RPATH', async () => {
    expect(await configure('GRAPH_LITE_LIBRARY_TYPE=SHARED')).toMatchObject({ stderr: '' });
    const fixed = await configure('GRAPH_LITE_LIBRARY_TYPE=STATIC', 'CMAKE_SKIP_RPATH=ON');
    expect(fixed).toMatchObject({ code: 0, stderr: '' });
  });

  it('is included before any test is registered', async () => {
    const root = await Bun.file(`${REPO_ROOT}/CMakeLists.txt`).text();
    const at = root.indexOf('include(TestRuntimePath)');
    expect(at).toBeGreaterThan(root.indexOf('if(ULSP_BUILD_TESTS)'));
    expect(at).toBeLessThan(root.indexOf('add_subdirectory(tests)'));
  });
});
