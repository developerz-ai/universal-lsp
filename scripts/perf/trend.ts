#!/usr/bin/env bun
/**
 * The nightly trend (docs/engine/performance.md §Gates, macro row): this run's
 * bench result beside the last runs' on main, one row per metric, and an
 * alert when a metric drifts more than 10% from the history's median. Never a
 * failure — runner noise is why macro numbers are a trend, not a gate
 * (scripts/perf/gate.ts is the gate) — but the alert lands as a workflow
 * warning and the table in the run's summary, and the JSON is the dashboard's
 * data.
 *
 *   bun run scripts/perf/trend.ts <result.json> <history dir> <out.json>
 *
 * <history dir> holds one directory per earlier run, named
 * `<ISO date>_<sha>`, each with that run's `<corpus>.json` (perf.yml
 * downloads them from the runs' artifacts).
 */
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

import type { Result } from './gate.ts';

export const ALERT = 0.1;
/** Columns of history shown in the table; the JSON keeps every point. */
export const SHOWN = 7;

export interface Point {
  /** `<ISO date>_<sha>`, or "this run". */
  run: string;
  metrics: Record<string, number>;
}

export interface TrendRow {
  metric: string;
  /** Oldest first, this run last. null: the metric did not exist then. */
  values: (number | null)[];
  median: number | null;
  /** current / median - 1, signed. */
  drift: number | null;
  alert: boolean;
}

function median(xs: number[]): number | null {
  if (xs.length === 0) return null;
  const s = [...xs].sort((a, b) => a - b);
  const mid = Math.floor(s.length / 2);
  return s.length % 2 ? (s[mid] as number) : ((s[mid - 1] as number) + (s[mid] as number)) / 2;
}

/** One row per metric of the current run, history oldest first. */
export function trend(history: Point[], current: Point): TrendRow[] {
  const ordered = [...history].sort((a, b) => a.run.localeCompare(b.run));
  return Object.entries(current.metrics).map(([metric, now]) => {
    const past = ordered.map((p) => p.metrics[metric] ?? null);
    const m = median(past.filter((v): v is number => v !== null));
    const drift = m === null || m === 0 ? null : now / m - 1;
    return {
      metric,
      values: [...past, now],
      median: m,
      drift,
      alert: drift !== null && Math.abs(drift) > ALERT,
    };
  });
}

export function markdownTrend(corpus: string, history: Point[], rows: TrendRow[]): string {
  const runs = [...history].sort((a, b) => a.run.localeCompare(b.run)).slice(-SHOWN);
  const heads = runs.map((p) => p.run.slice(0, 10));
  const pct = (x: number) => `${x >= 0 ? '+' : ''}${(x * 100).toFixed(1)}%`;
  const out = [
    `### perf trend: ${corpus} (${history.length} earlier runs on main)`,
    '',
    `| metric | ${[...heads, 'this run'].join(' | ')} | vs median | |`,
    `| --- | ${[...heads, 'this run'].map(() => '---').join(' | ')} | --- | --- |`,
  ];
  for (const r of rows) {
    const shown = r.values.slice(-(runs.length + 1)).map((v) => (v === null ? '—' : String(v)));
    out.push(
      `| ${r.metric} | ${shown.join(' | ')} | ${r.drift === null ? '—' : pct(r.drift)} | ${r.alert ? `⚠ past ±${ALERT * 100}%` : ''} |`,
    );
  }
  return out.join('\n');
}

/**
 * A workflow-command message: `%`, CR and LF escaped the way the runner
 * decodes them, so text from an artifact (outside data) can never end the
 * command and start another (a forged annotation or `::add-mask::`).
 */
export function commandText(text: string): string {
  return text.replaceAll('%', '%25').replaceAll('\r', '%0D').replaceAll('\n', '%0A');
}

/**
 * The earlier runs' results for `corpus` under `dir`. A run without one, or
 * with one that does not parse as a result (another run's artifact: outside
 * data), is skipped and reported in `skipped`, never fatal: the trend must not
 * stop the gate.
 */
export function readHistory(dir: string, corpus: string, skipped: string[] = []): Point[] {
  if (!existsSync(dir)) return [];
  const out: Point[] = [];
  for (const run of readdirSync(dir)) {
    const file = join(dir, run, `${corpus}.json`);
    if (!existsSync(file)) continue;
    try {
      const r = JSON.parse(readFileSync(file, 'utf8')) as Result;
      if (!r || typeof r.metrics !== 'object' || r.metrics === null) throw new Error('no metrics');
      const bad = Object.entries(r.metrics).find(([, v]) => !Number.isFinite(v));
      if (bad) throw new Error(`metric ${bad[0]} is not a finite number`);
      out.push({ run, metrics: r.metrics });
    } catch (e) {
      skipped.push(`${run}: ${(e as Error).message}`);
    }
  }
  return out;
}

async function main(argv: string[]): Promise<number> {
  if (argv.length !== 3) {
    console.error('usage: scripts/perf/trend.ts <result.json> <history dir> <out.json>');
    return 2;
  }
  const [resultFile, historyDir, outFile] = argv as [string, string, string];
  const result = (await Bun.file(resultFile).json()) as Result;
  const skipped: string[] = [];
  const history = readHistory(historyDir, result.corpus, skipped);
  for (const s of skipped) {
    console.log(`::notice title=perf trend::${commandText(`skipped history ${s}`)}`);
  }
  const rows = trend(history, { run: 'this run', metrics: result.metrics });
  const table = markdownTrend(result.corpus, history, rows);
  console.log(table);
  for (const r of rows.filter((row) => row.alert)) {
    console.log(
      `::warning title=perf trend (${commandText(result.corpus)})::${commandText(
        `${r.metric} moved ${((r.drift ?? 0) * 100).toFixed(1)}% from the median of the last ${history.length} runs on main`,
      )}`,
    );
  }
  await Bun.write(
    outFile,
    `${JSON.stringify({ corpus: result.corpus, history, current: result.metrics, rows }, null, 2)}\n`,
  );
  if (process.env.GITHUB_STEP_SUMMARY) {
    const before = await Bun.file(process.env.GITHUB_STEP_SUMMARY)
      .text()
      .catch(() => '');
    await Bun.write(process.env.GITHUB_STEP_SUMMARY, `${before}${table}\n\n`);
  }
  return 0;
}

if (import.meta.main) process.exit(await main(process.argv.slice(2)));
