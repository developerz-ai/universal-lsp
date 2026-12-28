import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, cpSync, mkdirSync, symlinkSync } from 'node:fs';
import { delimiter, join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';
import { lastRun } from './lib/test-run.ts';

setDefaultTimeout(60_000);

/**
 * A suite as gtest and tests/support/test_record.cpp make one, and a line in `runs` for each
 * process of it. `Pool.leaks` leaves something behind, which `Pool.minds` fails by.
 */
const SUITE = `
import { appendFileSync, readFileSync } from 'node:fs';
const args = process.argv.slice(2);
const file = args.find((a) => a.startsWith('--gtest_flagfile='));
const flags = file ? readFileSync(file.split('=')[1], 'utf8').trim().split('\\n') : args;
const say = (line) => appendFileSync(process.env.ULSP_TEST_RECORD, line + '\\n');
const names = flags.find((a) => a.startsWith('--gtest_filter=')).split('=')[1].split(':');
if (flags.includes('--gtest_shuffle')) names.reverse();
appendFileSync('runs', names.join(' ') + '\\n');
let left = false;
let failed = false;
for (const name of names) {
  say('begin ' + name);
  console.log('[ RUN      ] ' + name);
  if (name === 'Pool.crashes' && process.env.CRASH) process.kill(process.pid, 'SIGKILL');
  const bad = name === 'Pool.minds' && left;
  if (bad) console.log('left behind');
  failed ||= bad;
  left ||= name === 'Pool.leaks';
  say('end ' + name + (bad ? ' failed' : ' passed') + (name === 'Pool.slow' ? ' 6.5 1.5' : ' 0.01 12.5'));
}
process.exit(failed ? 1 : 0);
`;

/**
 * The driver in a copy of this checkout, whose ctest lists `names`, tests of that suite. `failed`
 * did in the run before.
 */
async function drive(
  names: string[],
  args: string[] = [],
  env: Record<string, string> = {},
  failed?: string[],
) {
  using scratch = scratchDir('ulsp-ctest-driver-');
  const root = scratch.dir;
  for (const path of ['scripts', 'CMakePresets.json', 'package.json'])
    cpSync(`${REPO_ROOT}/${path}`, join(root, path), { recursive: true });
  symlinkSync(`${REPO_ROOT}/node_modules`, join(root, 'node_modules'), 'junction');
  mkdirSync(join(root, 'stubs'));
  await Bun.write(join(root, 'suite.mjs'), SUITE);
  const tests = names.map((name) => ({
    name: `engine_pool_test.${name}`,
    command: [process.execPath, join(root, 'suite.mjs'), `--gtest_filter=${name}`],
    properties: [{ name: 'WORKING_DIRECTORY', value: root }],
  }));
  await Bun.write(join(root, 'list.json'), JSON.stringify({ tests }));
  if (failed) await Bun.write(join(root, 'build/dev/Testing/failed.json'), JSON.stringify(failed));
  const ctest = `#!/usr/bin/env bun
    require('node:fs').writeFileSync(${JSON.stringify(join(root, 'asked'))}, process.argv.slice(2).join(' '));
    process.stdout.write(require('node:fs').readFileSync(${JSON.stringify(join(root, 'list.json'))}, 'utf8'));`;
  await Bun.write(join(root, 'stubs/ctest'), ctest);
  chmodSync(join(root, 'stubs/ctest'), 0o755);
  // Where PATH finds no extensionless script (Windows), a .cmd launches the same one.
  await Bun.write(join(root, 'stubs/ctest.cmd'), '@bun "%~dp0ctest" %*\r\n');
  const result = await run(['bun', 'run', 'scripts/ctest.ts', '--preset', 'dev', ...args], root, {
    ...process.env,
    ...env,
    PATH: `${join(root, 'stubs')}${delimiter}${process.env.PATH ?? ''}`,
  });
  const read = async (path: string) => {
    const file = Bun.file(join(root, path));
    return (await file.exists()) ? await file.text() : '';
  };
  let ran: ReturnType<typeof lastRun> | undefined;
  try {
    ran = lastRun(join(root, 'build/dev'));
  } catch {}
  return {
    ...result,
    ran,
    failed: await read('build/dev/Testing/failed.json'),
    asked: await read('asked'),
    processes: (await read('runs')).trim().split('\n'),
  };
}

describe('scripts/ctest.ts', () => {
  it('runs the tests of a suite in one process, and keeps what each cost for the budget', async () => {
    const got = await drive(['Pool.one', 'Pool.two'], ['-R', 'pool', '-LE', 'slow']);
    expect(got).toMatchObject({ code: 0, stderr: '' });
    expect(got.asked).toBe('--preset dev -R pool -LE slow --show-only=json-v1');
    expect(got.processes).toEqual(['Pool.one Pool.two']);
    // What scripts/suite-costs.ts reads out of CI's logs.
    expect(got.stdout).toContain('✔  engine_pool_test: 2 tests, 0.0 s in 1 process\n');
    expect(got.ran?.map(({ test, cpu }) => [test.name, cpu])).toEqual([
      ['engine_pool_test.Pool.one', 12.5],
      ['engine_pool_test.Pool.two', 12.5],
    ]);
  });

  it('names the test a process died in, runs the others, and leaves no run to judge', async () => {
    const got = await drive(['Pool.one', 'Pool.crashes', 'Pool.two'], [], { CRASH: '1' });
    expect(got.code).toBe(1);
    expect(got.stderr).toMatch(/✖ {2}test engine_pool_test\.Pool\.crashes: (SIGKILL|exit 1)\n/);
    expect(got.stderr).toContain('   [ RUN      ] Pool.crashes\n');
    expect(got.stderr).toContain('✖  1 of 3 tests failed');
    expect(got.stderr).toContain("bin/dev test '^engine_pool_test\\.Pool\\.crashes'");
    expect(got.processes).toEqual(['Pool.one Pool.crashes Pool.two', 'Pool.crashes', 'Pool.two']);
    expect(got.stderr).toContain('All of them: bin/dev test --rerun-failed\n');
    expect(got.failed).toBe('["engine_pool_test.Pool.crashes"]');
    expect(got.ran).toBeUndefined();
  });

  it('names a test that is slow though it passed, and none that is not', async () => {
    const got = await drive(['Pool.one', 'Pool.slow']);
    expect(got.code).toBe(0);
    expect(got.stderr).toBe('!  slow: engine_pool_test.Pool.slow took 6.5 s, 1.5 s of CPU\n');
  });

  it('runs again what failed last time, by name, and nothing else', async () => {
    const names = ['Pool.one', 'Pool.two'];
    const rerun = (failed?: string[]) => drive(names, ['--rerun-failed'], {}, failed);
    const one = await rerun(['engine_pool_test.Pool.two']);
    expect(one).toMatchObject({ code: 0, processes: ['Pool.two'], failed: '[]' });
    // Its suite is built now, so that its tests are what did not run.
    expect((await rerun(['engine_pool_test_NOT_BUILT'])).processes).toEqual(['Pool.one Pool.two']);
    expect(await rerun([])).toMatchObject({ code: 0, processes: [''] });
    // Never green over a test it did not find, nor without a run before it.
    const gone = await rerun(['engine_pool_test.Pool.two', 'engine_pool_test.Pool.three']);
    expect(gone).toMatchObject({ code: 1, processes: [''] });
    expect(gone.stderr).toContain('engine_pool_test.Pool.three');
    expect(await rerun()).toMatchObject({ code: 1, processes: [''] });
  });

  it('shuffles each suite whole, and names a test that leans on a neighbour', async () => {
    const names = ['Pool.minds', 'Pool.leaks'];
    expect((await drive(names)).code).toBe(0);
    const got = await drive(names, ['--shuffle', '2']);
    expect(got.code).toBe(1);
    expect(got.stderr).toContain('Pool.minds: failed, and PASSES ALONE');
    expect(got.stderr).toContain('(--gtest_shuffle --gtest_random_seed=2)');
    expect(got.stderr).toContain('   left behind\n');
    // Not --rerun-failed: a shuffle leaves no run behind, and the test passes alone.
    expect(got.stderr).not.toContain('--rerun-failed');
    expect(got.stderr).toEndWith("--shuffle 2 -R '^(engine_pool_test)\\.'\n");
  });

  it('refuses a regex of which a branch matches nothing: what it names is not proven', async () => {
    const typo = await drive(['Pool.a'], ['-R', 'Pool|Pol\\.b']);
    expect(typo).toMatchObject({ code: 1 });
    expect(typo.stderr).toContain("no test matches 'Pol\\.b', a part of 'Pool|Pol\\.b'");
    expect((await drive(['Pool.a'], ['-R', 'Pool|a$'])).code).toBe(0);
    expect((await drive(['Pool.AB'], ['-R', '\\.Pool\\.(A|B)+$'])).code).toBe(0);
    // Another flag may have taken its tests out on purpose.
    expect((await drive(['Pool.a'], ['-R', 'Pool|gone', '-E', 'gone'])).code).toBe(0);
  });

  it('refuses to be green over nothing, and arguments it does not know', async () => {
    expect(await drive([])).toMatchObject({ code: 1 });
    expect(await drive(['Pool.one'], ['--shuffle', '1'])).toMatchObject({ code: 1 });
    expect(await drive(['Pool.one'], ['--output-on-failure'])).toMatchObject({ code: 2 });
    expect(await drive(['Pool.one'], ['-j', '0'])).toMatchObject({ code: 2 });
    expect(await drive(['Pool.one'], ['--rerun-failed', '-R', 'x'])).toMatchObject({ code: 2 });
  });
});
