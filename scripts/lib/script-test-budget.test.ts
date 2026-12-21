import { describe, expect, it } from 'bun:test';

import { run } from './cmd.ts';
import { fixture } from './fixture.ts';
import { GATE_STEPS, SCRIPT_TESTS_TREE } from './gate.ts';
import {
  aloneArgv,
  keyOf,
  parseJunit,
  SCRIPT_BUDGET_SECONDS,
  SCRIPT_EXEMPT,
  ScriptTestBudgetError,
  staleExemptions,
  suiteCpu,
} from './script-test-budget.ts';
import { overBudgetAlone } from './test-budget.ts';

/** Two tests of one name, 7 s and 1 s, and a skipped one, as bun reports them. */
const TWINS = `<testsuites name="bun test" tests="3" time="9.5">
  <testsuite name="scripts/t.test.ts" file="scripts/t.test.ts" tests="3">
    <testcase name="same" classname="" time="7" file="scripts/t.test.ts" line="4" />
    <testcase name="same" classname="" time="1" file="scripts/t.test.ts" line="5" />
    <testcase name="sk" classname="" time="0" file="scripts/t.test.ts" line="6">
      <skipped />
    </testcase>
  </testsuite>
</testsuites>
`;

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
      skipped: false,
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

  it('keeps the slower of two tests of one name, and marks a skipped one', () => {
    const tests = parseJunit(TWINS);
    expect(tests.get('scripts/t.test.ts > same')).toMatchObject({ seconds: 7, skipped: false });
    expect(tests.get('scripts/t.test.ts > sk')?.skipped).toBe(true);
  });

  it("takes each test's CPU in the suite, the most of a name, none for a skipped one", () => {
    const tests = parseJunit(TWINS);
    const record = (cpu: number) => ({ file: 'scripts/t.test.ts', name: 'same', cpu, at: 0 });
    // A two-core test under a second of wall still burns 8 s: CPU, never wall, is screened.
    expect([...suiteCpu(tests, [record(8), record(0.1)])]).toEqual([
      ['scripts/t.test.ts > same', 8],
    ]);
    expect(() => suiteCpu(tests, [])).toThrow("no CPU record of 'scripts/t.test.ts > same'");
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

it('holds one lock from the script tests through the budget that reads what they wrote', () => {
  // bin/check keeps a step's tree locked while consecutive steps name it: a second run in the
  // checkout waits, instead of emptying build/script-tests under this one.
  const at = GATE_STEPS.findIndex((s) => s.id === 'script-tests');
  expect(GATE_STEPS[at]?.tree).toBe(SCRIPT_TESTS_TREE);
  expect(GATE_STEPS[at + 1]).toMatchObject({ id: 'script-test-budget', tree: SCRIPT_TESTS_TREE });
});
