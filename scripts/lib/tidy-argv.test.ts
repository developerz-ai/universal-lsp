import { describe, expect, it } from 'bun:test';

import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { IGNORE_GCC_PCH } from './tidy-gcc.ts';
import { tidyArgv } from './tidy-scope.ts';

describe('tidyArgv', () => {
  it.each(['@café.cpp', '-x.cpp'])('anchors %s so it is a file, not an argument', (file) => {
    expect(tidyArgv(file, ['--extra-arg=-v'])[3]).toBe(`./${file}`);
  });

  it('names the file before passthrough args, so a `--` among them cannot swallow it', () => {
    // `bin/dev tidy --all -- -- -std=c++20`: after clang-tidy's own `--`
    // everything is a compiler flag, the source path included.
    expect(tidyArgv('engine/src/x.cpp', ['--', '-std=c++20'])).toEqual([
      PINNED_CLANG_TIDY,
      '-p',
      'build/dev',
      'engine/src/x.cpp',
      IGNORE_GCC_PCH,
      '--',
      '-std=c++20',
    ]);
  });

  it('runs the pinned binary against the dev compile database', () => {
    expect(tidyArgv('engine/src/x.cpp', ['--extra-arg=-v'])).toEqual([
      PINNED_CLANG_TIDY,
      '-p',
      'build/dev',
      'engine/src/x.cpp',
      IGNORE_GCC_PCH,
      '--extra-arg=-v',
    ]);
  });
});
