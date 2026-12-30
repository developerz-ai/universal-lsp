import { describe, expect, it } from 'bun:test';

import type { RunResult } from './cmd.ts';
import { ProveError, parseProofs, prove } from './prove.ts';

const LIST = `
# the engine first
wip/a 0123456789abcdef0123456789abcdef01234567 bin/dev test '^engine_mcp'
PROVE ! wip/a 89abcde bin/dev test '^engine_mcp'
wip/b fedcba9 --preset release bin/qa scip fmt && echo ok
`;

describe('parseProofs', () => {
  it('reads a line for each, one of a report as it is: must it fail, branch, commit, tree and the whole command', () => {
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
  const GREEN =
    '✔  engine_x_test: 9 tests, 0.1 s in 1 process\n✔  engine_y_test: 1 test, 0.1 s in 1 process\n' +
    '✔  10 tests passed in 2 s: 1 s of tests in 2 processes\n';
  const RED =
    '✖  test engine_x_test.X.Fails: failed\n   x_test.cpp:3: Failure\n✖  1 of 9 tests failed in 2 s\n';
  const BROKEN = 'FAILED: a.o\nx.cpp:3:1: error: no member named finish\nninja: build stopped.\n';
  const logs: Record<string, string> = {
    '/out/6/log.txt': GREEN,
    '/logs/7': RED,
    '/logs/8': BROKEN,
    '/out/9/log.txt': 'nothing of tests\n',
    '/out/10/log.txt': '✖  javapoet is not fetched (fix: bin/qa corpus fetch javapoet)\n',
    // What a script test makes a script say is no finding.
    '/out/11/log.txt': '✖  refused, as the test wants\n 3 pass\n 0 fail\n',
    '/logs/12': Array.from(
      { length: 40 },
      (_, i) => `FAILED: ${i}.o\nx${i}.cpp:3:1: error: no member named finish\n`,
    ).join(''),
    '/out/13/log.txt': '(fail) x > adds up\n\n 2 pass\n 1 fail\nRan 3 tests across 1 file.\n',
    // Thrown between two tests: bun counts it apart, and exits 1 all the same.
    '/out/14/log.txt': 'error: late\n\n 2 pass\n 0 fail\n 1 error\nRan 2 tests across 1 file.\n',
    '/logs/15': GREEN,
    '/out/17/log.txt': RED,
    '/out/16/log.txt': '✔  3 tests passed, 3 of them skipped, in 0 s: 0 s of tests in 1 process\n',
  };
  const passes = (n: number) => ({
    code: 0,
    stdout: `✔  done; what it wrote to $OUT is in /out/${n}\n`,
  });
  const fails = (n: number) => ({
    code: 1,
    // GitHub's answer to too many questions is in it too, with a link of its own.
    stderr:
      '!  gh run list: failed to get runs: HTTP 403 (https://docs.github.com/terms)\n' +
      `✖  failure: https://run/${n}\n   its log: /logs/${n}\n`,
  });
  /** What `bin/dev remote` ends with: its exit, and where the command's log came back. */
  const answers: Record<string, Partial<RunResult>> = {
    green: passes(6),
    red: fails(7),
    'bin/dev test X': passes(6),
    'bin/dev test Red': fails(7),
    'bin/dev test Broken': fails(8),
    'bin/dev test Nothing': passes(9),
    'for p in javapoet; do bin/qa smoke $p || true; done': passes(10),
    'bun test scripts/x.test.ts': passes(11),
    'bin/dev build': fails(12),
    'bun test scripts/x.test.ts || true': passes(13),
    'bun test scripts/late.test.ts || true': passes(14),
    'bin/dev test Red || true': passes(17),
    'bin/dev test X && false': fails(15),
    'bin/dev test Skipped': passes(16),
    'bin/dev test Lost': { code: 0, stdout: '' },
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
      log: async (path) => logs[path] ?? '',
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
    expect(done.said).toMatch(
      /✔ {2}wip\/a 0123456 {2}red: 1 of 9 tests failed, of engine_x_test, as it had to/,
    );
    expect(done.said).toContain('x_test.cpp:3: Failure');
    expect(done.said).toMatch(/✖ {2}wip\/a 0123456 {2}green: passed, and had to fail/);
  });

  it('says how many tests of which suites ran, and takes none for no proof', async () => {
    const done = await run('wip/a 0123456 bin/dev test X\nwip/a 0123456 bin/dev test Nothing');
    expect(done.wrong).toBe(1);
    expect(done.said).toMatch(/✔ .*test X: 10 tests ran, of engine_x_test engine_y_test/);
    expect(done.said).toMatch(/✖ .*test Nothing: no test ran/);
  });

  it('takes no exit 0 over a command that says it failed', async () => {
    const list = 'for p in javapoet; do bin/qa smoke $p || true; done';
    const done = await run(`wip/a 0123456 ${list}\nwip/a 0123456 bun test scripts/x.test.ts`);
    expect(done.wrong).toBe(1);
    expect(done.said).toMatch(/✖ .*done: exited 0, and its log says that something failed/);
    expect(done.said).toContain('   ✖  javapoet is not fetched');
    expect(done.said).toMatch(/✔ .*x\.test\.ts: 3 tests ran/);
  });

  it('takes no exit 0 over a test that failed, whoever ran it', async () => {
    const x = await run('wip/a 0123456 bun test scripts/x.test.ts || true');
    expect(x.wrong).toBe(1);
    expect(x.said).toMatch(/✖ .*true: exited 0, and 1 of 3 tests failed/);
    expect(x.said).toContain('(fail) x > adds up');
    const late = await run('wip/a 0123456 bun test scripts/late.test.ts || true');
    expect(late.said).toMatch(/✖ .*true: exited 0, and 1 of 3 tests failed/);
    const red = await run('wip/a 0123456 bin/dev test Red || true');
    expect(red.said).toMatch(/✖ .*true: exited 0, and 1 of 9 tests failed, of engine_x_test/);
  });

  it('takes no failure of something else for a test that had to fail', async () => {
    const done = await run('! wip/a 0123456 bin/dev test X && false');
    expect(done.wrong).toBe(1);
    expect(done.said).toMatch(/✖ .*false: failed, and none of its 10 tests did/);
  });

  it('takes tests that were all skipped for none', async () => {
    const done = await run('wip/a 0123456 bin/dev test Skipped');
    expect(done.wrong).toBe(1);
    expect(done.said).toMatch(/✖ .*test Skipped: no test ran/);
  });

  it('takes no exit 0 without the log that says what ran', async () => {
    const done = await run('wip/a 0123456 bin/dev test Lost');
    expect(done.wrong).toBe(1);
    expect(done.said).toMatch(/✖ .*test Lost: its log did not come back/);
  });

  it('names every error of a build that broke', async () => {
    const { said } = await run('wip/a 0123456 bin/dev build');
    for (let i = 0; i < 40; i++) expect(said).toContain(`x${i}.cpp:3:1: error:`);
  });

  it('takes a build that broke for no test that failed', async () => {
    const done = await run('! wip/a 0123456 bin/dev test Red\n! wip/a 0123456 bin/dev test Broken');
    expect(done.wrong).toBe(1);
    expect(done.said).toMatch(/✔ .*test Red: 1 of 9 tests failed, of engine_x_test, as it had to/);
    expect(done.said).toMatch(/✖ .*test Broken: no test ran/);
    expect(done.said).toContain('error: no member named finish');
  });

  it('takes a command that never ran for no failure of it', async () => {
    const done = await run('! wip/a 0123456 refused');
    expect(done.wrong).toBe(1);
    expect(done.said).toMatch(/✖ {2}wip\/a 0123456 {2}refused: did not run/);
    expect(done.said).toContain('looks like a secret: .env');
  });
});
