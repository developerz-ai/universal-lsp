import { describe, expect, it } from 'bun:test';
import { mkdirSync } from 'node:fs';
import { join } from 'node:path';

import {
  CtestCpuError,
  type CtestCpuRecord,
  parseLastTestCommands,
  readCtestCpu,
  runStart,
  suiteCpu,
} from './ctest-cpu.ts';
import { scratchDir } from './scratch.ts';
import { BUDGET_SECONDS, overBudgetAlone, parseLastTestLog } from './test-budget.ts';

/** LastTest.log as ctest writes it, trimmed: one block per [name, command, wall seconds]. */
const log = (entries: Array<[string, string[], number]>) =>
  'Start testing: Dec 21 12:57 CET\n' +
  '----------------------------------------------------------\n' +
  entries
    .map(
      ([name, argv, secs], i) =>
        `${i + 1}/${entries.length} Testing: ${name}\n` +
        `${i + 1}/${entries.length} Test: ${name}\n` +
        `Command: ${argv.map((a) => `"${a}"`).join(' ')}\n` +
        'Directory: /build/tests\n' +
        'Output:\n----------------------------------------------------------\n' +
        // A test may print anything, a look-alike Command line included.
        'Command: "/elsewhere/liar" "--gtest_filter=Lie.Lie"\n' +
        `<end of output>\nTest time = ${secs.toFixed(2).padStart(7)} sec\n` +
        '----------------------------------------------------------\nTest Passed.\n',
    )
    .join('\n');

const gtest = (suite: string, filter: string) => [
  `/build/tests/engine/${suite}`,
  `--gtest_filter=${filter}`,
  '--gtest_also_run_disabled_tests',
];

const now = new Date(2026, 11, 21, 13, 30);
const start = new Date(2026, 11, 21, 12, 57).getTime();
const record = (filter: string, cpu: number, at = start + 1000): CtestCpuRecord => ({
  filter,
  cpu,
  at,
});

describe('ctest CPU', () => {
  it('reads what ctest ran for each test, never a line the test printed', () => {
    const text = log([
      ['engine_pool_test.Pool.Spins', gtest('engine_pool_test', 'Pool.Spins'), 3],
      ['engine_cli_smoke.version', ['/build/ulsp', '--version'], 0.1],
    ]);
    expect([...parseLastTestCommands(text)]).toEqual([
      ['engine_pool_test.Pool.Spins', { suite: 'engine_pool_test', filter: 'Pool.Spins' }],
      ['engine_cli_smoke.version', { suite: 'ulsp', filter: undefined }],
    ]);
  });

  it('dates the run from its start line, in the latest year not ahead of now', () => {
    expect(runStart(log([]), now)).toBe(start);
    const newYear = new Date(2027, 0, 1, 0, 5);
    expect(runStart(log([]), newYear)).toBe(start); // a run that began last year
    expect(() => runStart('no start line\n', now)).toThrow(CtestCpuError);
  });

  // The reproducer of issue #393: N threads spinning for B/N + 1 s each passed a wall screen.
  it('screens a multithreaded test by the CPU it burned, not its wall time', async () => {
    const threads = 4;
    const wall = BUDGET_SECONDS / threads + 1;
    const text = log([
      ['engine_pool_test.Pool.Spins', gtest('engine_pool_test', 'Pool.Spins'), wall],
      ['engine_pool_test.Pool.Idles', gtest('engine_pool_test', 'Pool.Idles'), 0.2],
    ]);
    const records = new Map([
      ['engine_pool_test\nPool.Spins', record('Pool.Spins', threads * wall)],
      ['engine_pool_test\nPool.Idles', record('Pool.Idles', 0.1)],
    ]);
    const { cpu, unrecorded } = suiteCpu(
      parseLastTestLog(text),
      parseLastTestCommands(text),
      records,
      runStart(text, now),
    );
    expect(unrecorded).toEqual([]);
    const measured: string[] = [];
    const over = await overBudgetAlone(cpu, async (name) => {
      measured.push(name);
      return { wall, cpu: threads * wall };
    });
    expect(measured).toEqual(['engine_pool_test.Pool.Spins']);
    expect(over.map((o) => o.name)).toEqual(['engine_pool_test.Pool.Spins']);
  });

  it('measures alone every test that is not a gtest, whatever its wall time', async () => {
    const text = log([['engine_cli_smoke.version', ['/build/ulsp', '--version'], 0.1]]);
    const { cpu, unrecorded } = suiteCpu(
      parseLastTestLog(text),
      parseLastTestCommands(text),
      new Map(),
      runStart(text, now),
    );
    expect(cpu.size).toBe(0);
    expect(unrecorded).toEqual(['engine_cli_smoke.version']);
    const measured: string[] = [];
    const over = await overBudgetAlone(
      cpu,
      async (name) => {
        measured.push(name);
        return { wall: 0.1, cpu: 0.05 };
      },
      {},
      BUDGET_SECONDS,
      new Map([['engine_cli_smoke.version', 0.1]]),
    );
    expect(measured).toEqual(['engine_cli_smoke.version']);
    expect(over).toEqual([]);
  });

  it('refuses a gtest with no record of this run: its CPU is unknown', () => {
    const text = log([['engine_pool_test.Pool.Spins', gtest('engine_pool_test', 'Pool.Spins'), 3]]);
    const judge = (records: Map<string, CtestCpuRecord>) => () =>
      suiteCpu(parseLastTestLog(text), parseLastTestCommands(text), records, runStart(text, now));
    expect(judge(new Map())).toThrow(/left no CPU record of this run.*Pool\.Spins/);
    const stale = new Map([['engine_pool_test\nPool.Spins', record('Pool.Spins', 1, start - 1)]]);
    expect(judge(stale)).toThrow(CtestCpuError);
    // Another suite's test of the same name is not this one's.
    const other = new Map([['engine_other_test\nPool.Spins', record('Pool.Spins', 1)]]);
    expect(judge(other)).toThrow(CtestCpuError);
  });

  it('reads the records each suite wrote', async () => {
    using scratch = scratchDir('ulsp-ctest-cpu-');
    mkdirSync(join(scratch.dir, 'engine_pool_test'));
    await Bun.write(
      join(scratch.dir, 'engine_pool_test', '0123456789abcdef.json'),
      `${JSON.stringify(record('Pool.Spins', 12.5))}\n`,
    );
    expect([...readCtestCpu(scratch.dir)]).toEqual([
      ['engine_pool_test\nPool.Spins', record('Pool.Spins', 12.5)],
    ]);
    expect(readCtestCpu(join(scratch.dir, 'none')).size).toBe(0);
  });
});
