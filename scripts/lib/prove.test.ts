import { describe, expect, it } from 'bun:test';

import type { RunResult } from './cmd.ts';
import { ProveError, parseProofs, prove } from './prove.ts';

const LIST = `
# the engine first
wip/a 0123456789abcdef0123456789abcdef01234567 bin/dev test '^engine_mcp'
! wip/a 89abcde bin/dev test '^engine_mcp'
wip/b fedcba9 --preset release bin/qa scip fmt && echo ok
`;

describe('parseProofs', () => {
  it('reads a line for each: must it fail, branch, commit, tree and the whole command', () => {
    expect(parseProofs(LIST)).toEqual([
      {
        branch: 'wip/a',
        sha: '0123456789abcdef0123456789abcdef01234567',
        preset: 'dev',
        command: "bin/dev test '^engine_mcp'",
        fails: false,
      },
      {
        branch: 'wip/a',
        sha: '89abcde',
        preset: 'dev',
        command: "bin/dev test '^engine_mcp'",
        fails: true,
      },
      {
        branch: 'wip/b',
        sha: 'fedcba9',
        preset: 'release',
        command: 'bin/qa scip fmt && echo ok',
        fails: false,
      },
    ]);
  });

  it('refuses the whole list for one line it cannot read, before anything runs', () => {
    expect(() => parseProofs('wip/a HEAD true')).toThrow(ProveError);
    expect(() => parseProofs('wip/a 0123456')).toThrow(/line 1/);
    expect(() => parseProofs('\n# only words\n')).toThrow(/no line/);
  });
});

describe('prove', () => {
  const LOG =
    '✖  test engine_x_test.X.Fails: failed\n   x_test.cpp:3: Failure\n✖  1 of 9 tests failed\n';
  /** What `bin/dev remote` ends with: its exit, and whether the command's log came back. */
  const answers: Record<string, Partial<RunResult>> = {
    green: { code: 0 },
    red: { code: 1, stderr: '✖  failure: https://run/7\n   its log: /logs/7\n' },
    refused: { code: 1, stderr: '✖  looks like a secret: .env. Nothing was pushed.\n' },
  };
  const said: string[] = [];
  const run = async (list: string) => {
    said.length = 0;
    const argvs: string[][] = [];
    const wrong = await prove(parseProofs(list), {
      remote: async (argv) => {
        argvs.push(argv);
        return { code: 0, stdout: '', stderr: '', ...answers[argv.at(-1) as string] };
      },
      log: async (path) => (path === '/logs/7' ? LOG : ''),
      say: (line) => said.push(line),
    });
    return { wrong, argvs, said: said.join('\n') };
  };

  it('runs each from its commit, and says of a red one what failed', async () => {
    const done = await run('wip/a 0123456 green\nwip/b 89abcde --preset asan red');
    expect(done.argvs).toEqual([
      ['--preset', 'dev', '--commit', 'wip/a@0123456', 'green'],
      ['--preset', 'asan', '--commit', 'wip/b@89abcde', 'red'],
    ]);
    expect(done.wrong).toBe(1);
    expect(done.said).toMatch(/✔ {2}wip\/a 0123456 {2}green/);
    expect(done.said).toMatch(/✖ {2}wip\/b 89abcde {2}red.*https:\/\/run\/7/);
    expect(done.said).toContain('test engine_x_test.X.Fails: failed');
  });

  it('holds a commit with the test alone to a failure, and shows of what', async () => {
    const done = await run('! wip/a 0123456 red\n! wip/a 0123456 green');
    expect(done.wrong).toBe(1);
    expect(done.said).toMatch(/✔ {2}wip\/a 0123456 {2}red: failed, as it had to/);
    expect(done.said).toContain('x_test.cpp:3: Failure');
    expect(done.said).toMatch(/✖ {2}wip\/a 0123456 {2}green: passed, and had to fail/);
  });

  it('takes a command that never ran for no failure of it', async () => {
    const done = await run('! wip/a 0123456 refused');
    expect(done.wrong).toBe(1);
    expect(done.said).toMatch(/✖ {2}wip\/a 0123456 {2}refused: did not run/);
    expect(done.said).toContain('looks like a secret: .env');
  });
});
