import { describe, expect, it } from 'bun:test';

import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { parseTidyArgs, TidyUsageError, tidyArgv } from './tidy-scope.ts';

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
      'build/dev/tidy-db',
      'engine/src/x.cpp',
      '--',
      '-std=c++20',
    ]);
  });

  it('silences no compiler warning: a database clang can read is the fix (tidy-db.ts)', () => {
    expect(tidyArgv('engine/src/x.cpp', []).join(' ')).not.toMatch(/-Wno-|-w\b/);
  });

  it("runs the pinned binary against the dev tree's database, without its compiled headers", () => {
    expect(tidyArgv('engine/src/x.cpp', ['--extra-arg=-v'])).toEqual([
      PINNED_CLANG_TIDY,
      '-p',
      'build/dev/tidy-db',
      'engine/src/x.cpp',
      '--extra-arg=-v',
    ]);
  });
});

describe('parseTidyArgs', () => {
  it('defaults to the changed files and every core', () => {
    expect(parseTidyArgs([], 8)).toEqual({ mode: '--changed', jobs: 8, plan: false, extra: [] });
    // `bin/dev tidy -j 2`: a job count alone must not lose the default scope.
    expect(parseTidyArgs(['-j', '2'], 8)).toEqual({
      mode: '--changed',
      jobs: 2,
      plan: false,
      extra: [],
    });
  });

  it('splits its own flags from clang-tidy arguments at --', () => {
    expect(parseTidyArgs(['--all', '-j', '3', '--', '--extra-arg=-v', '--all'], 8)).toEqual({
      mode: '--all',
      jobs: 3,
      plan: false,
      extra: ['--extra-arg=-v', '--all'],
    });
  });

  it('takes one slice of the selection, or plans the slices', () => {
    expect(parseTidyArgs(['--all', '--shard', '2/4'], 8)).toMatchObject({
      mode: '--all',
      shard: { index: 2, count: 4 },
      plan: false,
    });
    expect(parseTidyArgs(['--plan'], 8)).toMatchObject({ mode: '--changed', plan: true });
  });

  it('takes the paths behind --files, and none without it', () => {
    const args = parseTidyArgs(['--files', 'a.cpp', '-j', '2', 'b.hpp', '--', '-x'], 8);
    expect(args).toMatchObject({ mode: '--files', files: ['a.cpp', 'b.hpp'], jobs: 2 });
  });

  it.each([
    [['--all', '--changed']],
    [['-j']],
    [['-j', '0']],
    [['-j', 'many']],
    [['--everything']],
    [['a.cpp']],
    [['--files']],
    [['--files', 'a.cpp', '--plan']],
    [['--shard']],
    [['--shard', '0/4']],
    [['--shard', '5/4']],
    [['--shard', '2']],
    [['--shard', '1/4x']],
    [['--plan', '--shard', '1/4']],
    // What CI passes if its scope expression ever evaluates to nothing.
    [['']],
  ])('rejects %p', (argv) => {
    expect(() => parseTidyArgs(argv, 8)).toThrow(TidyUsageError);
  });

  it.each([
    '--fix',
    '-fix',
    '--fix-errors',
    '--fix-notes',
    '--export-fixes=fixes.yaml',
    '-export-fixes',
    // A response file can carry any of the above past this check.
    '@args.rsp',
  ])('rejects %s: every worker could write the same files', (flag) => {
    expect(() => parseTidyArgs(['--all', '--', flag], 8)).toThrow(TidyUsageError);
  });
});
