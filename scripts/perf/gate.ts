#!/usr/bin/env bun
/**
 * The perf gate (docs/engine/performance.md §Gates): compares a bench result
 * (bench/index_bench.ts --json) with its committed baseline
 * (bench/baselines/<corpus>.json) and fails on a regression past a metric's
 * tolerance. Runs at each engine release, and on a PR only when it changes the
 * gate itself: macro numbers carry runner noise, which is what the per-metric tolerance absorbs.
 *
 *   bun run scripts/perf/gate.ts <result.json> <baseline.json>
 *
 * A baseline changes only in a PR that says why — the same rule as
 * docs/graph-lite/benchmark.md. An improvement past the tolerance is reported
 * ("re-pin"), never silently absorbed. A metric may also carry its spec
 * `target` (docs/engine/performance.md): past it the gate fails however small
 * the drift, so tolerances cannot creep a met target back out of reach.
 */

export type Better = 'lower' | 'higher';

export interface Pinned {
  value: number;
  /** Allowed relative drift, e.g. 0.1 = 10%. */
  tolerance: number;
  better: Better;
  /** The spec target: a hard bound on the `better` side's opposite. */
  target?: number;
}

export interface Baseline {
  corpus: string;
  /** Where and when the values were measured: a baseline is only as good as its box. */
  box: string;
  metrics: Record<string, Pinned>;
}

export interface Result {
  corpus: string;
  metrics: Record<string, number>;
}

export type Verdict = 'ok' | 'regressed' | 'improved' | 'missing' | 'no baseline' | 'off target';

export interface Row {
  metric: string;
  baseline: number;
  measured: number | null;
  /** measured / baseline - 1, signed; null when missing. */
  delta: number | null;
  tolerance: number;
  verdict: Verdict;
  target?: number;
  better: Better;
}

export class PerfGateError extends Error {}

/** Validates a parsed baseline at the seam where it enters. */
export function parseBaseline(raw: unknown, file: string): Baseline {
  const b = raw as Baseline;
  if (!b || typeof b.corpus !== 'string' || typeof b.box !== 'string' || !b.metrics) {
    throw new PerfGateError(`${file}: needs "corpus", "box" and "metrics"`);
  }
  if (Object.keys(b.metrics).length === 0) {
    throw new PerfGateError(`${file}: pins nothing, so any result would pass`);
  }
  for (const [name, p] of Object.entries(b.metrics)) {
    const valid =
      Number.isFinite(p?.value) &&
      p.value > 0 &&
      Number.isFinite(p.tolerance) &&
      p.tolerance > 0 &&
      (p.better === 'lower' || p.better === 'higher');
    if (!valid) {
      throw new PerfGateError(
        `${file}: metric "${name}" needs value > 0, tolerance > 0 and better "lower"|"higher"`,
      );
    }
    if (
      p.target !== undefined &&
      !(Number.isFinite(p.target) && meets(p.value, p.target, p.better))
    ) {
      throw new PerfGateError(
        `${file}: metric "${name}" is pinned at ${p.value}, past its own target ${p.target}`,
      );
    }
  }
  return b;
}

const isTime = (metric: string) => /_ms(_|$)/.test(metric);

function meets(value: number, target: number, better: Better): boolean {
  return better === 'lower' ? value <= target : value >= target;
}

export function compare(result: Result, baseline: Baseline): Row[] {
  if (result.corpus !== baseline.corpus) {
    throw new PerfGateError(
      `result is for corpus "${result.corpus}", baseline for "${baseline.corpus}"`,
    );
  }
  return Object.entries(baseline.metrics).map(([metric, pin]) => {
    const measured = result.metrics[metric];
    // No call takes 0 ms: that is the time of one nobody made, and would read as an improvement.
    if (measured === undefined || !Number.isFinite(measured) || (measured <= 0 && isTime(metric))) {
      return {
        metric,
        baseline: pin.value,
        measured: null,
        delta: null,
        tolerance: pin.tolerance,
        verdict: 'missing',
        target: pin.target,
        better: pin.better,
      };
    }
    const delta = measured / pin.value - 1;
    const worse = pin.better === 'lower' ? delta : -delta;
    const verdict: Verdict =
      pin.target !== undefined && !meets(measured, pin.target, pin.better)
        ? 'off target'
        : worse > pin.tolerance
          ? 'regressed'
          : worse < -pin.tolerance
            ? 'improved'
            : 'ok';
    return {
      metric,
      baseline: pin.value,
      measured,
      delta,
      tolerance: pin.tolerance,
      verdict,
      target: pin.target,
      better: pin.better,
    };
  });
}

export function failed(rows: Row[]): boolean {
  return rows.some(
    (r) => r.verdict === 'regressed' || r.verdict === 'missing' || r.verdict === 'off target',
  );
}

export function markdown(corpus: string, rows: Row[]): string {
  const pct = (x: number) => `${x >= 0 ? '+' : ''}${(x * 100).toFixed(1)}%`;
  const out = [
    `### perf: ${corpus}`,
    '',
    '| metric | baseline | measured | delta | tolerance | verdict |',
    '| --- | --- | --- | --- | --- | --- |',
  ];
  for (const r of rows) {
    const verdict =
      r.verdict === 'improved'
        ? 'improved (re-pin)'
        : r.verdict === 'off target'
          ? `off target (${r.better === 'lower' ? '≤' : '≥'} ${r.target})`
          : r.verdict;
    out.push(
      `| ${r.metric} | ${r.baseline} | ${r.measured ?? '—'} | ${r.delta === null ? '—' : pct(r.delta)} | ±${(r.tolerance * 100).toFixed(0)}% | ${verdict} |`,
    );
  }
  return out.join('\n');
}

/** The rows a slower machine moves: wall clock. Sizes and counts read the same on each. */
const wallClock = (r: Row) => isTime(r.metric) && r.delta !== null;

/**
 * What a reader needs beside the table: how far the wall clock as a whole is from the
 * baseline's, and each regressed row against that. Hosted runners differ by up to 2.7 in speed.
 * It judges nothing: a change that slows every row down reads the same as a slow runner. The
 * verdicts are not scaled by a benchmark whose code did not change either: over four runs of
 * v0.8's branch the spread of the rows was 25% as measured, 31% as a share of
 * `search_fuzzy_p99_ms` and 16% as a share of their median.
 */
export function pace(rows: Row[]): string {
  const deltas = rows
    .filter(wallClock)
    .map((r) => r.delta as number)
    .sort((a, b) => a - b);
  if (deltas.length < 5) return ''; // a few rows say nothing of the machine
  const middle = deltas[Math.floor(deltas.length / 2)] as number;
  const pct = (x: number) => `${x >= 0 ? '+' : ''}${(x * 100).toFixed(0)}%`;
  const own = rows
    .filter((r) => wallClock(r) && (r.verdict === 'regressed' || r.verdict === 'off target'))
    .map((r) => `${r.metric} ${pct((1 + (r.delta as number)) / (1 + middle) - 1)}`);
  return (
    `The median of ${deltas.length} wall-clock rows is ${pct(middle)} against the baseline: a slower ` +
    'or faster runner moves them all, a change to one path moves its own.' +
    (own.length === 0 ? '' : ` Red rows against that median: ${own.join(', ')}.`)
  );
}

async function main(argv: string[]): Promise<number> {
  if (argv.length !== 2) {
    console.error('usage: scripts/perf/gate.ts <result.json> <baseline.json>');
    return 2;
  }
  const [resultFile, baselineFile] = argv;
  const result = (await Bun.file(resultFile).json()) as Result;
  const baseline = parseBaseline(await Bun.file(baselineFile).json(), baselineFile);
  const rows = compare(result, baseline);
  const table = [markdown(result.corpus, rows), pace(rows)].filter(Boolean).join('\n\n');
  console.log(table);
  if (process.env.GITHUB_STEP_SUMMARY) {
    await Bun.write(
      process.env.GITHUB_STEP_SUMMARY,
      `${await Bun.file(process.env.GITHUB_STEP_SUMMARY)
        .text()
        .catch(() => '')}${table}\n\n`,
    );
  }
  if (failed(rows)) {
    console.error(
      `perf gate: a metric regressed past its tolerance or its target, or is missing, against ${baselineFile}. ` +
        'Find the commit (the release trend), fix it, or re-pin in a PR that says why.',
    );
    return 1;
  }
  return 0;
}

if (import.meta.main) process.exit(await main(process.argv.slice(2)));
