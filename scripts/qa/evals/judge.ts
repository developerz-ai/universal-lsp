/**
 * `bin/qa judge [evals.json]` — scores each answer `bin/qa evals` recorded
 * against its case's rubric (evals/rubrics/*.md) with a headless `claude -p`
 * that sees the question, the rubric and the answer — never the arm, and runs
 * no tools. The exact checks already ran in `evals`; this is the quality half
 * of slice 22's "≥ codegraph on answer quality".
 *
 * Writes `<dir>/judged.json` beside the input and prints the mean score per
 * arm, normalized to 0..1 so rubrics with different scales average.
 */
import { readdirSync } from 'node:fs';
import { dirname, join } from 'node:path';

import { has } from '../../lib/cmd.ts';
import { ok, step, warn } from '../../lib/log.ts';
import { parseArgs } from '../lib/args.ts';
import { REPO_ROOT } from '../lib/paths.ts';
import { timed } from '../lib/proc.ts';
import { QaError } from '../lib/stats.ts';
import { markdownTable } from '../lib/table.ts';
import { loadSuites } from './run.ts';
import type { RunRecord } from './suite.ts';

const SCALE = /Score 0–(\d+)/;

/** The top of the rubric's `Score 0–N` scale. */
export function maxScore(rubric: string): number {
  const m = SCALE.exec(rubric);
  if (!m) throw new QaError('the rubric states no "Score 0–N" scale; add that line');
  return Number(m[1]);
}

export function judgePrompt(question: string, rubric: string, answer: string): string {
  return [
    'You grade one answer to a question about a code repository, using the rubric.',
    'Reply with exactly one line of JSON and nothing else: {"score": <integer>, "why": "<one sentence>"}',
    '',
    '<question>',
    question,
    '</question>',
    '',
    '<rubric>',
    rubric.trim(),
    '</rubric>',
    '',
    '<answer>',
    answer.trim(),
    '</answer>',
  ].join('\n');
}

export function parseVerdict(text: string, max: number): { score: number; why: string } {
  const m = /\{[^{}]*"score"[^{}]*\}/.exec(text);
  if (!m) throw new QaError(`no JSON verdict in the judge's reply: ${text.slice(0, 200)}`);
  const v = JSON.parse(m[0]) as { score?: unknown; why?: unknown };
  if (!Number.isInteger(v.score) || (v.score as number) < 0 || (v.score as number) > max)
    throw new QaError(`judge score ${String(v.score)} is outside 0..${max}`);
  return { score: v.score as number, why: typeof v.why === 'string' ? v.why : '' };
}

export function summarize(
  rows: Array<{ arm: string; score: number; max: number }>,
): Array<{ arm: string; cases: number; mean: number }> {
  const by = new Map<string, number[]>();
  for (const r of rows) by.set(r.arm, [...(by.get(r.arm) ?? []), r.score / r.max]);
  return [...by.entries()]
    .map(([arm, s]) => ({ arm, cases: s.length, mean: s.reduce((a, b) => a + b, 0) / s.length }))
    .sort((a, b) => a.arm.localeCompare(b.arm));
}

interface EvalRow {
  suite: string;
  case: string;
  arm: string;
  record: RunRecord | null;
}

function latestEvals(): string {
  const root = join(REPO_ROOT, 'tmp/qa');
  const dirs = readdirSync(root).sort().reverse();
  for (const d of dirs)
    if (readdirSync(join(root, d)).includes('evals.json')) return join(root, d, 'evals.json');
  throw new QaError('no tmp/qa/<date>/evals.json yet: run `bin/qa evals` first, or pass a path');
}

export async function judgeMain(args: string[]): Promise<number> {
  const p = parseArgs(args, ['--model']);
  const input = p.positional[0] ?? latestEvals();
  if (!(await has('claude'))) {
    warn('judge skipped: the `claude` CLI is not installed');
    return 0;
  }
  const rows = (await Bun.file(input).json()) as EvalRow[];
  const { suites } = await loadSuites();
  const judged: Array<EvalRow & { score: number; max: number; why: string }> = [];
  for (const r of rows) {
    if (!r.record || r.record.isError) continue;
    const c = suites.find((s) => s.name === r.suite)?.cases.find((x) => x.id === r.case);
    if (!c) throw new QaError(`${input}: ${r.suite}/${r.case} is in no current suite`);
    const rubric = await Bun.file(join(REPO_ROOT, 'evals', c.rubric)).text();
    const max = maxScore(rubric);
    step(`judging ${r.suite}/${r.case} (${judged.length + 1})`);
    const argv = ['claude', '-p', judgePrompt(c.question, rubric, r.record.answer)];
    argv.push('--output-format', 'json', '--allowedTools', '', '--no-session-persistence');
    if (p.values['--model']) argv.push('--model', p.values['--model']);
    const t = await timed(argv, {
      cwd: dirname(input),
      scratch: dirname(input),
      timeoutMs: 300_000,
    });
    if (t.code !== 0) throw new QaError(`claude -p exited ${t.code}: ${t.stderr.slice(0, 300)}`);
    const reply = (JSON.parse(t.stdout) as { result?: string }).result ?? '';
    judged.push({ ...r, max, ...parseVerdict(reply, max) });
  }
  await Bun.write(join(dirname(input), 'judged.json'), `${JSON.stringify(judged, null, 2)}\n`);
  console.log(
    markdownTable(
      ['arm', 'cases', 'mean score (0..1)'],
      summarize(judged).map((s) => [s.arm, s.cases, s.mean]),
    ),
  );
  ok(`verdicts in ${join(dirname(input), 'judged.json')}`);
  return 0;
}
