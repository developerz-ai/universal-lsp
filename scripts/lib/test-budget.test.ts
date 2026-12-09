import { describe, expect, it } from 'bun:test';

import { BUDGET_SECONDS, EXEMPT, overBudget, parseLastTestLog } from './test-budget.ts';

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
});
