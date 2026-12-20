import { describe, expect, it } from 'bun:test';

import { run } from './cmd.ts';
import { fixture } from './fixture.ts';
import {
  aloneArgv,
  keyOf,
  parseJunit,
  SCRIPT_BUDGET_SECONDS,
  SCRIPT_EXEMPT,
  ScriptTestBudgetError,
  staleExemptions,
} from './script-test-budget.ts';
import { overBudgetAlone } from './test-budget.ts';

/** The shape bun's JUnit reporter writes, trimmed: a file, then its describe blocks, nested. */
const REPORT = `<?xml version="1.0" encoding="UTF-8"?>
<testsuites name="bun test" tests="3">
  <testsuite name="scripts/a.test.ts" file="scripts/a.test.ts" tests="3">
    <testcase name="top level" classname="" time="0.01" file="scripts/a.test.ts" line="3" />
    <testsuite name="a tree&apos;s &lt;header&gt;" file="scripts/a.test.ts" line="5" tests="2">
      <testsuite name="inner" file="scripts/a.test.ts" line="6" tests="1">
        <testcase name="builds &quot;it&quot; &amp; reads it" classname="inner" time="7.5" file="scripts/a.test.ts" line="7" />
      </testsuite>
      <testcase name="after the inner block" classname="a tree&apos;s &lt;header&gt;" time="0.2" file="scripts/a.test.ts" line="9" />
    </testsuite>
  </testsuite>
</testsuites>
`;

describe('the script test budget', () => {
  it('reads each test with its file, its describe blocks and its wall time', () => {
    const tests = parseJunit(REPORT);
    expect([...tests.keys()]).toEqual([
      'scripts/a.test.ts > top level',
      'scripts/a.test.ts > a tree\'s <header> > inner > builds "it" & reads it',
      "scripts/a.test.ts > a tree's <header> > after the inner block",
    ]);
    expect(tests.get("scripts/a.test.ts > a tree's <header> > after the inner block")).toEqual({
      file: 'scripts/a.test.ts',
      path: ["a tree's <header>"],
      name: 'after the inner block',
      seconds: 0.2,
    });
  });

  it('refuses a report with no test, or a test it cannot place', () => {
    expect(() => parseJunit('<testsuites name="bun test" tests="0"></testsuites>')).toThrow(
      ScriptTestBudgetError,
    );
    expect(() =>
      parseJunit('<testsuite name="f"><testcase name="x" time="1" /></testsuite>'),
    ).toThrow('without file, name or time');
  });

  it('judges by CPU alone, against its own budget', async () => {
    const tests = parseJunit(REPORT);
    const times = new Map([...tests].map(([key, t]) => [key, t.seconds]));
    const slow = 'scripts/a.test.ts > a tree\'s <header> > inner > builds "it" & reads it';
    const burnsCpu = async () => ({ wall: 7, cpu: SCRIPT_BUDGET_SECONDS + 1 });
    const burns = await overBudgetAlone(times, burnsCpu, {}, SCRIPT_BUDGET_SECONDS);
    expect(burns.map((o) => o.name)).toEqual([slow]);
    const waits = async () => ({ wall: 7, cpu: 0.1 });
    expect(await overBudgetAlone(times, waits, {}, SCRIPT_BUDGET_SECONDS)).toEqual([]);
    const exempt = { [slow]: 'its cost is the property' };
    expect(await overBudgetAlone(times, burnsCpu, exempt, 5)).toEqual([]);
  });

  it('re-runs exactly the one test, whatever its name holds', async () => {
    const fx = await fixture({
      'x.test.ts': [
        "import { describe, it } from 'bun:test';",
        "describe('a (b) [c]', () => {",
        "  it('d.* e', () => {});",
        "  it('d.* e and more', () => { throw new Error('ran a neighbour'); });",
        '});',
        '',
      ].join('\n'),
    });
    try {
      const argv = aloneArgv({ file: 'x.test.ts', path: ['a (b) [c]'], name: 'd.* e' });
      const ran = await run(argv, fx.root);
      expect(ran.stdout + ran.stderr).toContain(' 1 pass');
      expect(ran.code).toBe(0);
    } finally {
      fx.dispose();
    }
  });

  it('names an exemption whose test is gone, but not one whose file did not run', () => {
    const tests = parseJunit(REPORT);
    const gone = 'scripts/a.test.ts > renamed since';
    const elsewhere = 'scripts/b.test.ts > not run';
    const kept = keyOf({ file: 'scripts/a.test.ts', path: [], name: 'top level' });
    const exempt = { [gone]: 'x', [elsewhere]: 'x', [kept]: 'x' };
    expect(staleExemptions(tests, exempt)).toEqual([gone]);
  });

  it('gives every exemption its reason', () => {
    for (const [key, why] of Object.entries(SCRIPT_EXEMPT)) {
      expect(key.split(' > ').length).toBeGreaterThanOrEqual(2);
      expect(why.length).toBeGreaterThan(40);
    }
  });
});
