import { describe, expect, it } from 'bun:test';
import { chmodSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';

/**
 * cmake/BuildSpeed.cmake, configured for real in a throwaway project. Its
 * probes land in CMakeCache.txt, and a cache is exactly where a wrong answer
 * outlives the box that produced it.
 */
describe('cmake/BuildSpeed.cmake', () => {
  it('re-probes ccache after the cached one is uninstalled, and keeps the header time checks', async () => {
    const root = mkdtempSync(join(tmpdir(), 'ulsp-build-speed-'));
    const fake = `${root}/tools/ccache`;
    try {
      await Bun.write(
        `${root}/src/CMakeLists.txt`,
        [
          'cmake_minimum_required(VERSION 3.24)',
          'project(probe LANGUAGES C CXX)',
          `include("${REPO_ROOT}/cmake/BuildSpeed.cmake")`,
          // `$` + `{`, so the linter does not read CMake's syntax as a broken template.
          'file(WRITE "$' +
            '{CMAKE_BINARY_DIR}/launcher.txt" "$' +
            '{CMAKE_CXX_COMPILER_LAUNCHER}")',
          '',
        ].join('\n'),
      );
      await Bun.write(fake, '#!/bin/sh\nexec "$@"\n');
      chmodSync(fake, 0o755);

      const configure = async () => {
        const res = await run([
          'cmake',
          '-S',
          `${root}/src`,
          '-B',
          `${root}/build`,
          `-DCMAKE_PROGRAM_PATH=${root}/tools`,
        ]);
        if (res.code !== 0) throw new Error(`cmake configure failed:\n${res.stdout}${res.stderr}`);
        return readFileSync(`${root}/build/launcher.txt`, 'utf8');
      };

      const first = await configure();
      expect(first).toContain(fake);
      // These two sloppiness flags let a header saved mid-compile poison the cache.
      expect(first).not.toContain('include_file_mtime');
      expect(first).not.toContain('include_file_ctime');

      rmSync(fake);
      expect(await configure()).not.toContain(fake);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  }, 120_000);
});
