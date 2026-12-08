import { describe, expect, it } from 'bun:test';

import { BUDGETS, budgetsFromDoc, judge } from './timings.ts';

const doc = await Bun.file(`${import.meta.dir}/../../docs/standards/dev-loop.md`).text();

describe('dev-loop timings', () => {
  it('reads each budget the doctor measures from the dev-loop table, so the two cannot drift', () => {
    const table = budgetsFromDoc(doc);
    for (const b of BUDGETS)
      expect({ loop: b.loop, s: table.get(b.loop) }).toEqual({ loop: b.loop, s: b.budgetS });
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
