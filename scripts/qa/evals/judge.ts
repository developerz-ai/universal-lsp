/**
 * `bin/qa judge [evals.json]` — scores each answer `bin/qa evals` recorded
 * against its case's rubric (evals/rubrics/*.md) with a headless `claude -p`
 * that sees the question, the rubric and the answer — never the arm — with no
 * built-in tools and no MCP server. The exact checks already ran in `evals`;
 * this is the quality half of slice 22's "≥ codegraph on answer quality".
 *
 * Writes `<dir>/judged.json` beside the input and prints the mean score per
 * arm over every case, normalized to 0..1 so rubrics with different scales
 * average. A failed run scores 0; an arm that skipped a case is "incomplete".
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

/**
 * Mean score per arm, normalized to 0..1. A failed run arrives as a row
 * scoring 0, never as a missing row: an arm that answers one case perfectly and
 * fails eleven must not outscore one that answers all twelve well. An arm with
 * no row for one of `allCases` (it was skipped) is `complete: false`, and its
 * mean is no basis for a parity claim.
 */
export function summarize(
  rows: Array<{ arm: string; case: string; score: number; max: number }>,
  allCases: string[],
): Array<{ arm: string; cases: number; mean: number; complete: boolean }> {
  const by = new Map<string, Map<string, number>>();
  for (const r of rows) {
    const arm = by.get(r.arm) ?? new Map<string, number>();
    arm.set(r.case, r.score / r.max);
    by.set(r.arm, arm);
  }
  return [...by.entries()]
    .map(([arm, scores]) => {
      const values = [...scores.values()];
      return {
        arm,
        cases: values.length,
        mean: values.reduce((a, b) => a + b, 0) / values.length,
        complete: allCases.every((c) => scores.has(c)),
      };
    })
    .sort((a, b) => a.arm.localeCompare(b.arm));
}

/**
 * The judge's command line. `--tools ""` removes every built-in tool
 * (`--allowedTools` only pre-approves); `--strict-mcp-config` with an empty
 * config keeps the user's and the project's MCP servers out.
 */
export function judgeArgv(prompt: string, emptyMcpConfig: string, model?: string): string[] {
  const argv = ['claude', '-p', prompt, '--output-format', 'json', '--tools', ''];
  argv.push('--strict-mcp-config', '--mcp-config', emptyMcpConfig, '--no-session-persistence');
  if (model) argv.push('--model', model);
  return argv;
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

export async function judgeMain(
  args: string[],
  hasCli: (bin: string) => Promise<boolean> = has,
): Promise<number> {
  const p = parseArgs(args, ['--model']);
  // First: a run that judged nothing must never look like one that judged.
  if (!(await hasCli('claude')))
    throw new QaError(
      'the `claude` CLI is not on PATH, so nothing was judged. Install it and re-run',
    );
  const input = p.positional[0] ?? latestEvals();
  const rows = (await Bun.file(input).json()) as EvalRow[];
  const { suites } = await loadSuites();
  const emptyMcp = join(dirname(input), 'judge-mcp.json');
  await Bun.write(emptyMcp, '{"mcpServers":{}}\n');
  const key = (r: EvalRow) => `${r.suite}/${r.case}`;
  const allCases = [...new Set(rows.map(key))];
  const judged: Array<EvalRow & { score: number; max: number; why: string }> = [];
  for (const r of rows) {
    if (!r.record) continue; // a skipped arm: no row, so the summary marks it incomplete
    const c = suites.find((s) => s.name === r.suite)?.cases.find((x) => x.id === r.case);
    if (!c) throw new QaError(`${input}: ${key(r)} is in no current suite`);
    const rubric = await Bun.file(join(REPO_ROOT, 'evals', c.rubric)).text();
    const max = maxScore(rubric);
    if (r.record.isError) {
      judged.push({ ...r, max, score: 0, why: 'the run failed: no answer to judge' });
      continue;
    }
    step(`judging ${key(r)} (${judged.length + 1})`);
    const prompt = judgePrompt(c.question, rubric, r.record.answer);
    const t = await timed(judgeArgv(prompt, emptyMcp, p.values['--model']), {
      cwd: dirname(input),
      scratch: dirname(input),
      timeoutMs: 300_000,
    });
    if (t.code !== 0) throw new QaError(`claude -p exited ${t.code}: ${t.stderr.slice(0, 300)}`);
    const reply = (JSON.parse(t.stdout) as { result?: string }).result ?? '';
    judged.push({ ...r, max, ...parseVerdict(reply, max) });
  }
  await Bun.write(join(dirname(input), 'judged.json'), `${JSON.stringify(judged, null, 2)}\n`);
  const summary = summarize(
    judged.map((j) => ({ arm: j.arm, case: key(j), score: j.score, max: j.max })),
    allCases,
  );
  console.log(
    markdownTable(
      ['arm', 'cases', 'mean score (0..1)', 'coverage'],
      summary.map((s) => [s.arm, s.cases, s.mean, s.complete ? 'complete' : 'incomplete']),
    ),
  );
  if (summary.some((s) => !s.complete))
    warn('an arm skipped cases: its mean is not comparable with a complete arm');
  ok(`verdicts in ${join(dirname(input), 'judged.json')}`);
  return 0;
}
