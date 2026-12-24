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
import { TESTS } from './gate.ts';

export interface Loop {
  /** The Loop cell of the dev-loop table, verbatim: its budget is read from there. */
  loop: string;
  /** Commands run in order; the whole sequence is timed. */
  argv: string[][];
}

export const DEV_LOOP_DOC = 'docs/standards/dev-loop.md';

/** One .cpp and the suite that covers it: a stable, cheap target. */
const ONE_CPP = 'engine/src/core/error.cpp';

export const LOOPS: Loop[] = [
  {
    loop: 'Edit one `.cpp` → rebuild + run its suite',
    argv: [
      ['touch', ONE_CPP],
      ['cmake', '--build', '--preset', 'dev', '--target', 'engine_error_test'],
      [...TESTS, '--preset', 'dev', '-R', '^engine_error_test\\.'],
    ],
  },
  {
    loop: '`bin/check --files`',
    argv: [['bin/check', '--files', ONE_CPP, 'scripts/doctor.ts']],
  },
  { loop: '`bin/check --changed`', argv: [['bin/check', '--changed']] },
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

/** The table's budget for `loop`, in seconds; a missing row is an error naming the fix. */
export function budgetFor(table: Map<string, number>, loop: string): number {
  const s = table.get(loop);
  if (s === undefined)
    throw new TimingsError(
      `${DEV_LOOP_DOC} §Speed budgets has no "≤ N s" row for ${loop}. ` +
        'Fix: restore the row, or drop the loop from LOOPS in scripts/lib/timings.ts.',
    );
  return s;
}

export class TimingsError extends Error {}

export function judge(ms: number, budgetS: number): { good: boolean; detail: string } {
  const s = (ms / 1000).toFixed(1);
  return ms <= budgetS * 1000
    ? { good: true, detail: `${s} s (budget ${budgetS} s)` }
    : { good: false, detail: `${s} s — over the ${budgetS} s budget` };
}
