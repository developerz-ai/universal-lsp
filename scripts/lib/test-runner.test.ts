import { describe, expect, it } from 'bun:test';

import type { Test } from './ctest-list.ts';
import type { ProcessResult } from './test-process.ts';
import { runBatch, runBatches, type Start } from './test-runner.ts';

const test = (filter: string): Test => ({
  name: `a_test.${filter}`,
  suite: 'a_test',
  filter,
  argv: ['/a_test', `--gtest_filter=${filter}`],
  cwd: '/',
  env: {},
  passes: [],
  slots: 1,
  isolated: false,
});

interface Behaviour {
  /** Fails, wherever it runs. */
  fails?: boolean;
  /** Fails when one of these ran before it in its process. */
  minds?: string;
  /** Ends the process: as it runs, before it begins, or as the process exits. */
  dies?: 'running' | 'before' | 'at exit';
  hangs?: boolean;
}

/** A suite that behaves as told; `starts` is what each process was asked to run. */
function suite(behaviour: Record<string, Behaviour>) {
  const starts: string[][] = [];
  const start: Start = async (tests) => {
    const names = tests.map(({ filter = '' }) => filter);
    starts.push(names);
    const ended: ProcessResult['ended'] = new Map();
    let output = '';
    const end = (rest: Partial<ProcessResult>): ProcessResult => ({
      ended,
      hung: false,
      wall: 1,
      cpu: 1,
      output,
      ...rest,
    });
    for (const [i, name] of names.entries()) {
      const does = behaviour[name] ?? {};
      if (does.dies === 'before') return end({ died: 'SIGABRT' });
      output += `[ RUN      ] ${name}\nsays ${name}\n`;
      if (does.dies === 'running') return end({ open: name, died: 'SIGSEGV' });
      if (does.hangs) return end({ open: name, died: 'SIGKILL', hung: true });
      const failed = does.fails || (does.minds && names.slice(0, i).includes(does.minds));
      ended.set(name, { outcome: failed ? 'failed' : 'passed', wall: 0.1, cpu: 0.2 });
    }
    if (names.some((name) => behaviour[name]?.dies === 'at exit')) return end({ died: 'exit 23' });
    return end([...ended.values()].some((e) => e.outcome === 'failed') ? { died: 'exit 1' } : {});
  };
  return { start, starts };
}

const NAMES = ['A.one', 'A.two', 'B.one', 'B.two', 'B.three'];

/** Each test's outcome, and what is said of a failure, in the order they were asked for. */
async function verdicts(behaviour: Record<string, Behaviour>) {
  const { start, starts } = suite(behaviour);
  const tests = NAMES.map(test);
  const got = await runBatch({ tests, seconds: 1, slots: 1 }, start);
  // Each test has one verdict, whatever happened.
  expect(got.map((verdict) => verdict.test.name).sort()).toEqual(
    tests.map(({ name }) => name).sort(),
  );
  const failed = got.filter(({ outcome }) => outcome === 'failed');
  return {
    starts,
    failed: Object.fromEntries(failed.map(({ test, why }) => [test.filter, why])),
    output: Object.fromEntries(failed.map(({ test, output }) => [test.filter, output])),
    got,
  };
}

describe('a batch of tests in one process', () => {
  it('is one process when all pass, with a cost for each', async () => {
    const { starts, failed, got } = await verdicts({});
    expect(starts).toEqual([NAMES]);
    expect(failed).toEqual({});
    expect(got[0]).toEqual({ test: test('A.one'), outcome: 'passed', wall: 0.1, cpu: 0.2 });
  });

  it('names a test that crashes, and runs those after it in another process', async () => {
    const { starts, failed, output } = await verdicts({ 'A.two': { dies: 'running' } });
    expect(failed).toEqual({ 'A.two': 'SIGSEGV' });
    expect(output).toEqual({ 'A.two': '[ RUN      ] A.two\nsays A.two\n' });
    expect(starts).toEqual([NAMES, ['A.two'], NAMES.slice(2)]);
  });

  it('names a test that hangs, waits for it once, and goes on after it', async () => {
    const { failed, starts } = await verdicts({
      'A.one': { hangs: true },
      'B.two': { dies: 'running' },
      'B.three': { fails: true },
    });
    expect(failed).toEqual({
      'A.one': 'hung',
      'B.two': 'SIGSEGV',
      'B.three': 'failed',
    });
    expect(starts.flat().filter((name) => name === 'A.one')).toHaveLength(1);
  });

  it('says of a failure that it passes alone: it is a neighbour, or chance', async () => {
    const { failed } = await verdicts({ 'B.one': { minds: 'A.one' }, 'B.two': { fails: true } });
    expect(failed['B.two']).toBe('failed');
    expect(failed['B.one']).toContain('failed, and PASSES ALONE: a test before it in its process');
    expect(failed['B.one']).toContain('or it fails now and then');
  });

  it('finds which test a process dies of as it exits: a leak has no test of its own', async () => {
    expect((await verdicts({ 'B.one': { dies: 'at exit' } })).failed).toEqual({
      'B.one': 'exit 23 after the test had passed',
    });
    // Beside a failure too: gtest's own exit is 1.
    expect(
      (await verdicts({ 'B.one': { dies: 'at exit' }, 'A.one': { fails: true } })).failed,
    ).toEqual({ 'A.one': 'failed', 'B.one': 'exit 23 after the test had passed' });
  });

  it('fails the tests of a suite whose set-up dies, and runs the others', async () => {
    const dies = { dies: 'before' } as const;
    const all = { 'B.one': dies, 'B.two': dies, 'B.three': dies };
    const { failed, starts } = await verdicts(all);
    expect(failed).toEqual({ 'B.one': 'SIGABRT', 'B.two': 'SIGABRT', 'B.three': 'SIGABRT' });
    expect(starts.length).toBeLessThan(6);
  });

  it('is red when the process dies and no test does it alone', async () => {
    const start: Start = async (tests) => {
      const { start } = suite({});
      return { ...(await start(tests)), ...(tests.length > 1 ? { died: 'exit 66' } : {}) };
    };
    const got = await runBatch({ tests: NAMES.map(test), seconds: 1, slots: 1 }, start);
    const failed = got.filter(({ outcome }) => outcome === 'failed');
    expect(failed).toHaveLength(1);
    expect(failed[0]?.why).toContain('exit 66 with 5 tests in one process, in none of them');
  });

  it('refuses a suite that records nothing: its tests would pass unseen', async () => {
    const start: Start = async () => ({ ended: new Map(), hung: false, wall: 1, output: '' });
    await expect(runBatch({ tests: NAMES.map(test), seconds: 1, slots: 1 }, start)).rejects.toThrow(
      'ulsp_add_test',
    );
  });

  it('fails what was not built, and judges a program that is no gtest as ctest does', async () => {
    const one = async (over: Partial<Test>, result: Partial<ProcessResult>) => {
      const plain = { ...test('x'), filter: undefined, ...over } as Test;
      const start: Start = async () => ({
        ended: new Map(),
        hung: false,
        wall: 1,
        output: '',
        ...result,
      });
      const [verdict] = await runBatch({ tests: [plain], seconds: 1, slots: 1 }, start);
      return [verdict?.outcome, verdict?.why];
    };
    expect(await one({ argv: [] }, {})).toEqual(['failed', 'its program is not built']);
    expect(await one({}, {})).toEqual(['passed', undefined]);
    expect(await one({}, { died: 'exit 2' })).toEqual(['failed', 'exit 2']);
    // gtest is green over a filter that matches nothing: a gtest says that it ran, or did not.
    expect(await one({ filter: 'A.gone' }, {})).toEqual([
      'failed',
      expect.stringContaining('recorded no test'),
    ]);
    // engine_cli_smoke.utf8 is a refusal, exit 2, that must name the path as it was given.
    const passes = ["'[^?]*' is not a directory", '^fine\n$'];
    const refusal = { died: 'exit 2', output: "ulsp: '/b/中' is not a directory\n" };
    expect(await one({ passes }, refusal)).toEqual(['passed', undefined]);
    expect(await one({ passes }, { output: 'fine\n' })).toEqual(['passed', undefined]);
    expect(await one({ passes }, { output: "'/b/?' is not a directory" })).toEqual([
      'failed',
      'printed something else',
    ]);
    // A property says what CMake reads: a brace is one, where `-R` takes it for a typing error.
    expect(await one({ passes: ['value{2}'] }, { output: 'a value{2}\n' })).toEqual([
      'passed',
      undefined,
    ]);
    // What it printed is no excuse for how it ended. Windows has a crash as an exit code.
    for (const died of ['SIGSEGV', 'exit 3221225477'])
      expect(await one({ passes }, { ...refusal, died })).toEqual(['failed', died]);
    // Stopped for its silence: Windows' taskkill leaves an exit code a program may choose too.
    for (const died of ['SIGKILL', 'exit 1'])
      expect(await one({ passes }, { ...refusal, died, hung: true })).toEqual([
        'failed',
        'stopped: silent for 1 s',
      ]);
  });
});

describe('the workers', () => {
  it('hold as many batches as fit, and give one that wants more than all of them all', async () => {
    let running = 0;
    let most = 0;
    const alone: string[] = [];
    const slots: Record<string, number> = { 'A.one': 9, 'A.two': 2 };
    const start: Start = async ([only]) => {
      const name = only?.filter ?? '';
      const takes = Math.min(slots[name] ?? 1, 3);
      running += takes;
      most = Math.max(most, running);
      if (takes === 3 && running === 3) alone.push(name);
      await Bun.sleep(1);
      running -= takes;
      return suite({}).start([test(name)]);
    };
    const reported: string[] = [];
    await runBatches(
      NAMES.map((name) => ({ tests: [test(name)], seconds: 1, slots: slots[name] ?? 1 })),
      3,
      start,
      (verdicts) => reported.push(...verdicts.map((verdict) => verdict.test.filter ?? '')),
    );
    expect(reported.sort()).toEqual([...NAMES].sort());
    expect(most).toBe(3);
    expect(alone).toEqual(['A.one']);
  });

  it('stop at an error of the run itself, once those at work are done', async () => {
    const started: string[] = [];
    let running = 0;
    const start: Start = async ([only]) => {
      started.push(only?.filter ?? '');
      if (only?.filter === 'A.one') throw new Error('no such program');
      running++;
      await Bun.sleep(5);
      running--;
      return suite({}).start([only as Test]);
    };
    const batches = NAMES.map((name) => ({ tests: [test(name)], seconds: 1, slots: 1 }));
    await expect(runBatches(batches, 2, start, () => {})).rejects.toThrow('no such program');
    expect(started).toEqual(['A.one', 'A.two']);
    expect(running).toBe(0);
  });
});
