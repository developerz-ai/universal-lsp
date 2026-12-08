/**
 * `bin/dev doctor --timings`: runs the inner-loop commands of
 * docs/standards/dev-loop.md §Speed budgets and judges each against its
 * budget. The budgets are read from that table, not restated here — the doc
 * and the doctor cannot disagree (scripts/lib/timings.test.ts).
 *
 * Only the loops cheap enough to run on demand are measured. The full gate,
 * a cold setup and PR CI are timed where they run (`time heavy bin/check`, the
 * CI run page, `scripts/ci-minutes.ts`).
 */
export interface Budget {
  /** The Loop cell of the dev-loop table, verbatim. */
  loop: string;
  budgetS: number;
  /** Commands run in order; the whole sequence is timed. */
  argv: string[][];
}

/** One .cpp and the suite that covers it: a stable, cheap target. */
const ONE_CPP = 'engine/src/core/error.cpp';

export const BUDGETS: Budget[] = [
  {
    loop: 'Edit one `.cpp` → rebuild + run its suite',
    budgetS: 5,
    argv: [
      ['touch', ONE_CPP],
      ['cmake', '--build', '--preset', 'dev', '--target', 'engine_error_test'],
      ['ctest', '--preset', 'dev', '-R', '^engine_error_test\\.'],
    ],
  },
  {
    loop: '`bin/check --files`',
    budgetS: 3,
    argv: [['bin/check', '--files', ONE_CPP, 'scripts/doctor.ts']],
  },
  { loop: '`bin/check --changed`', budgetS: 30, argv: [['bin/check', '--changed']] },
];

/** Loop cell → budget in seconds, from the dev-loop table's `≤ N s` / `≤ N min` cells. */
export function budgetsFromDoc(markdown: string): Map<string, number> {
  const out = new Map<string, number>();
  for (const line of markdown.split('\n')) {
    const cells = line.split('|').map((c) => c.trim());
    const m = /^≤ (\d+) (s|min)\b/.exec(cells[2] ?? '');
    if (cells[1] && m) out.set(cells[1], Number(m[1]) * (m[2] === 'min' ? 60 : 1));
  }
  return out;
}

export function judge(ms: number, budgetS: number): { good: boolean; detail: string } {
  const s = (ms / 1000).toFixed(1);
  return ms <= budgetS * 1000
    ? { good: true, detail: `${s} s (budget ${budgetS} s)` }
    : { good: false, detail: `${s} s — over the ${budgetS} s budget` };
}
