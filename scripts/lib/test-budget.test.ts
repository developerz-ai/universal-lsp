import { describe, expect, it } from 'bun:test';

import {
  BUDGET_SECONDS,
  EXEMPT,
  overBudget,
  overBudgetAlone,
  parseLastTestLog,
  parseTestCommands,
} from './test-budget.ts';

/** The shape `ctest` writes to Testing/Temporary/LastTest.log, trimmed. */
const log = (entries: Array<[string, number]>) =>
  entries
    .map(
      ([name, secs], i) =>
        `${i + 1}/${entries.length} Testing: ${name}\n` +
        `${i + 1}/${entries.length} Test: ${name}\n` +
        `Command: "/build/x" "--gtest_filter=${name}"\n` +
        'Directory: /build/tests\n' +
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

  it('re-measures an overrun alone: a busy machine is not a slow test', async () => {
    const times = new Map([
      ['loaded.L.onlySlowUnderLoad', 10.31],
      ['slow.S.slowAlone', 14],
      ['fast.F.fast', 0.2],
    ]);
    const measured: string[] = [];
    const alone = { 'loaded.L.onlySlowUnderLoad': 3.5, 'slow.S.slowAlone': 12.5 };
    const over = await overBudgetAlone(times, async (name) => {
      measured.push(name);
      return alone[name as keyof typeof alone] ?? 0;
    });
    // Only the overruns cost a second run; only the one slow on its own fails.
    expect(measured.sort()).toEqual(['loaded.L.onlySlowUnderLoad', 'slow.S.slowAlone']);
    expect(over).toEqual([{ name: 'slow.S.slowAlone', seconds: 14, alone: 12.5 }]);
  });

  it('never re-measures an exempt test', async () => {
    const name = Object.keys(EXEMPT)[0] as string;
    const over = await overBudgetAlone(new Map([[name, BUDGET_SECONDS + 5]]), async () => {
      throw new Error('measured an exempt test');
    });
    expect(over).toEqual([]);
  });

  it("reads each test's command and directory, to run it again without ctest", () => {
    const commands = parseTestCommands(
      log([
        ['a.A.fast', 0.08],
        ['b.B.slow', 31.5],
      ]),
    );
    expect(commands.get('b.B.slow')).toEqual({
      argv: ['/build/x', '--gtest_filter=b.B.slow'],
      cwd: '/build/tests',
    });
    expect(commands.size).toBe(2);
  });

  it("takes ctest's arguments verbatim: spaces kept, a backslash is a backslash", () => {
    const text =
      '1/1 Test: q.Q.t\n' +
      'Command: "/b/x y\\z/t" "--gtest_filter=Q.t"\n' +
      'Directory: /b\n' +
      'Output:\n';
    expect(parseTestCommands(text).get('q.Q.t')?.argv).toEqual([
      '/b/x y\\z/t',
      '--gtest_filter=Q.t',
    ]);
  });

  it('ignores Command: and Directory: lines a test printed in its output', () => {
    const text =
      '1/1 Test: p.P.t\n' +
      'Command: "/b/real" "--gtest_filter=P.t"\n' +
      'Directory: /b\n' +
      'Output:\n' +
      '----------------------------------------------------------\n' +
      'Command: "/bin/rm" "-rf" "/"\n' +
      'Directory: /\n';
    expect(parseTestCommands(text).get('p.P.t')).toEqual({
      argv: ['/b/real', '--gtest_filter=P.t'],
      cwd: '/b',
    });
  });
});
