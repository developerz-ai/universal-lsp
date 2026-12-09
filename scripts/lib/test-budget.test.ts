import { describe, expect, it } from 'bun:test';

import {
  BUDGET_SECONDS,
  EXEMPT,
  measureCommand,
  overBudget,
  overBudgetAlone,
  parseLastTestLog,
  registeredCommand,
  WALL_GUARD_SECONDS,
} from './test-budget.ts';

/** The shape `ctest` writes to Testing/Temporary/LastTest.log, trimmed. */
const log = (entries: Array<[string, number]>) =>
  entries
    .map(
      ([name, secs], i) =>
        `${i + 1}/${entries.length} Testing: ${name}\n` +
        `${i + 1}/${entries.length} Test: ${name}\n` +
        'Command: "/build/x" "--gtest_filter=A.B"\n' +
        'Output:\n----------------------------------------------------------\n' +
        '[==========] Running 1 test\n' +
        `<end of output>\nTest time = ${secs.toFixed(2).padStart(7)} sec\n` +
        '----------------------------------------------------------\nTest Passed.\n',
    )
    .join('\n');

describe('test budget', () => {
  it('reads every test and its time from the last run', () => {
    const times = parseLastTestLog(
      log([
        ['a.A.fast', 0.08],
        ['b.B.slow', 31.5],
      ]),
    );
    expect([...times]).toEqual([
      ['a.A.fast', 0.08],
      ['b.B.slow', 31.5],
    ]);
  });

  it("reads ctest's timing, never a look-alike line the test itself printed", () => {
    const text = log([['liar.L.prints', 12]]).replace(
      '[==========] Running 1 test\n',
      '[==========] Running 1 test\nTest time =    0.01 sec\n',
    );
    expect([...parseLastTestLog(text)]).toEqual([['liar.L.prints', 12]]);
  });

  it('fails closed on a log with no timings: an empty run proves nothing', () => {
    expect(() => parseLastTestLog('Start testing: Dec 08\nEnd testing: Dec 08\n')).toThrow(
      /no test timings/,
    );
  });

  it('flags a test over budget, slowest first, and spares an exempt one', () => {
    const times = parseLastTestLog(
      log([
        ['under', BUDGET_SECONDS - 0.01],
        ['over', BUDGET_SECONDS + 1],
        ['worst', BUDGET_SECONDS * 3],
        ['labelled', BUDGET_SECONDS * 9],
      ]),
    );
    expect(overBudget(times, { labelled: 'its cost is the property' })).toEqual([
      { name: 'worst', seconds: BUDGET_SECONDS * 3 },
      { name: 'over', seconds: BUDGET_SECONDS + 1 },
    ]);
  });

  it('every exemption names its reason', () => {
    for (const [name, reason] of Object.entries(EXEMPT)) {
      expect(name).toMatch(/^\w+\.\S+$/);
      expect(reason.length).toBeGreaterThan(20);
    }
  });

  it('judges an overrun by its CPU time alone: blocked I/O is not a slow test', async () => {
    const times = new Map([
      ['io.T.blockedOnFsync', 10.06],
      ['cpu.T.burnsTheCore', 14],
      ['hang.T.wallOverTheGuard', 70],
      ['fast.F.fast', 0.2],
    ]);
    const measured: string[] = [];
    const alone: Record<string, { wall: number; cpu: number }> = {
      'io.T.blockedOnFsync': { wall: 9.9, cpu: 0.04 },
      'cpu.T.burnsTheCore': { wall: 12.6, cpu: 12.5 },
      'hang.T.wallOverTheGuard': { wall: WALL_GUARD_SECONDS + 5, cpu: 0.1 },
    };
    const over = await overBudgetAlone(times, async (name) => {
      measured.push(name);
      return alone[name] ?? { wall: 0, cpu: 0 };
    });
    // Only suite overruns are re-run; CPU decides, wall only past the hang guard.
    expect(measured.sort()).toEqual([
      'cpu.T.burnsTheCore',
      'hang.T.wallOverTheGuard',
      'io.T.blockedOnFsync',
    ]);
    expect(over).toEqual([
      { name: 'hang.T.wallOverTheGuard', seconds: 70, wall: WALL_GUARD_SECONDS + 5, cpu: 0.1 },
      { name: 'cpu.T.burnsTheCore', seconds: 14, wall: 12.6, cpu: 12.5 },
    ]);
  });

  it('measures a real process: a blocking wait is wall time, a busy loop is CPU time', async () => {
    // Real children, short: the property is the split between the two clocks.
    const blocked = await measureCommand(['sleep', '0.6'], process.cwd());
    expect(blocked.code).toBe(0);
    expect(blocked.wall).toBeGreaterThanOrEqual(0.55);
    expect(blocked.cpu).toBeLessThan(0.2);
    const busy = await measureCommand(
      [process.execPath, '-e', 'const end = Date.now() + 600; while (Date.now() < end) {}'],
      process.cwd(),
    );
    expect(busy.code).toBe(0);
    expect(busy.cpu).toBeGreaterThanOrEqual(0.45);
  });

  it('never re-measures an exempt test', async () => {
    const name = Object.keys(EXEMPT)[0] as string;
    const over = await overBudgetAlone(new Map([[name, BUDGET_SECONDS + 5]]), async () => {
      throw new Error('measured an exempt test');
    });
    expect(over).toEqual([]);
  });

  it("takes a re-run's command from what ctest registered, never from the log", () => {
    const showOnly = {
      tests: [
        {
          name: 'a.A.t',
          command: ['/b/x y\\z', '--gtest_filter=A.t'],
          properties: [
            { name: 'LABELS', value: ['unit'] },
            { name: 'WORKING_DIRECTORY', value: '/b/tests' },
          ],
        },
      ],
    };
    expect(registeredCommand(showOnly, 'a.A.t')).toEqual({
      argv: ['/b/x y\\z', '--gtest_filter=A.t'],
      cwd: '/b/tests',
    });
    expect(registeredCommand(showOnly, 'b.B.t')).toBeUndefined();
  });

  it('fails loudly on ctest output it cannot read', () => {
    expect(() => registeredCommand({}, 'a.A.t')).toThrow('no `tests` array');
    expect(() => registeredCommand({ tests: [{ name: 'a.A.t' }] }, 'a.A.t')).toThrow(
      'no command or WORKING_DIRECTORY',
    );
  });
});
