import { describe, expect, it } from 'bun:test';

import { budgetFor, budgetsFromDoc, judge, LOOPS } from './timings.ts';

const doc = await Bun.file(`${import.meta.dir}/../../docs/standards/dev-loop.md`).text();

describe('dev-loop timings', () => {
  it('every loop the doctor measures has a budget row in the dev-loop table', () => {
    const table = budgetsFromDoc(doc);
    for (const b of LOOPS) expect(budgetFor(table, b.loop)).toBeGreaterThan(0);
  });

  // The doctor reads the number at run time: editing the table moves the verdict.
  it('takes the budget from the table, and names the fix when a row is gone', () => {
    const table = budgetsFromDoc('| `bin/check --files` | ≤ 4 s | x |');
    expect(budgetFor(table, '`bin/check --files`')).toBe(4);
    expect(() => budgetFor(table, '`bin/check --changed`')).toThrow(/dev-loop\.md/);
  });

  it('judges a run against its budget, naming both numbers', () => {
    expect(judge(2_400, 3)).toEqual({ good: true, detail: '2.4 s (budget 3 s)' });
    expect(judge(31_000, 30)).toEqual({ good: false, detail: '31.0 s — over the 30 s budget' });
  });

  it('parses `≤ N s` cells and skips rows without a budget', () => {
    expect(() => budgetsFromDoc('| Loop | Budget |\n| --- | --- |\n')).not.toThrow();
    expect(budgetsFromDoc('| `bin/check --files` | ≤ 3 s | x |').get('`bin/check --files`')).toBe(
      3,
    );
  });
});
