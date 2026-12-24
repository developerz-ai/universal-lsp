/**
 * What a smoke run must show, as pure functions over its measurements. Budgets come
 * from docs/engine/performance.md (spec §13); each check names the row it enforces.
 *
 * Three verdicts: `pass`, `fail` (a defect or a missed budget) and `gap` (the engine
 * does not report the number yet, so nothing can be checked — itself a finding).
 *
 * The three macro numbers (full index time, init peak RSS, on-disk index ratio) of a
 * corpus with a smoke baseline (bench/baselines/smoke/<repo>.json) are graded the way
 * scripts/perf/gate.ts grades a bench, because performance.md §Gates makes macro
 * numbers a trend, never an absolute gate: past the pinned value's tolerance fails, and
 * the spec budget is a hard ceiling as soon as the pinned value meets it.
 */
import { type Baseline, compare, parseBaseline } from '../perf/gate.ts';
import { median } from './lib/stats.ts';
import { at, list } from './lib/ulsp.ts';
import type { LanguageCensus } from './lib/workspace.ts';

export const BUDGET = {
  /** "Full index, 1M LOC mixed, warm page cache ≤ 8 s", scaled by LOC, 1 s floor. */
  indexMsPerMloc: 8000,
  indexFloorMs: 1000,
  /** "No-op sync ≤ 200 ms". */
  noopSyncMs: 200,
  /**
   * A one-shot CLI question is a cold process: "warm restart → first answer ≤ 250 ms".
   * The same bound covers sync after a one-file edit (restart + one file).
   */
  firstAnswerMs: 250,
  /** "Daemon anon RSS per 1M-LOC workspace ≤ 150 MB"; init's peak is the closest a CLI run shows. */
  rssMibPerMloc: 150,
  rssFloorMib: 64,
  /** "On-disk index ≤ 0.5× source size". */
  indexToSource: 0.5,
  /** Files the engine calls `unparsed` or `failed`, as a share of the index. */
  unparsedShare: 0.05,
} as const;

export type Verdict = 'pass' | 'fail' | 'gap';

/** What a smoke baseline pins: exactly these, all `better: "lower"`, no stored `target`. */
export const SMOKE_METRICS = ['index_ms', 'init_rss_mib', 'index_to_source'] as const;
type SmokeMetric = (typeof SMOKE_METRICS)[number];

export class SmokeBaselineError extends Error {}

/** The `corpus` a smoke baseline names: the repo and its pin, so a pin bump forces a re-pin. */
export const smokeCorpus = (repo: string, pin: string) => `${repo} ${pin}`;

/**
 * Validates a smoke baseline at the seam where it enters. The spec budget is not stored:
 * it is computed per run and held as a ceiling whenever the pinned value meets it, so a
 * baseline can neither carry a stale target nor quietly drop a met one.
 */
export function parseSmokeBaseline(raw: unknown, file: string, corpus: string): Baseline {
  const b = parseBaseline(raw, file);
  const fix =
    're-measure with `bin/check --deep` on an idle machine and re-pin in a PR that says why';
  if (b.corpus !== corpus) {
    throw new SmokeBaselineError(
      `${file}: pinned for "${b.corpus}", the run is "${corpus}" — the corpus pin moved; ${fix}`,
    );
  }
  const names = Object.keys(b.metrics).sort();
  if (names.join() !== [...SMOKE_METRICS].sort().join()) {
    throw new SmokeBaselineError(
      `${file}: pins [${names.join(', ')}]; a smoke baseline pins exactly [${SMOKE_METRICS.join(', ')}]`,
    );
  }
  for (const [name, p] of Object.entries(b.metrics)) {
    if (p.better !== 'lower' || p.target !== undefined) {
      throw new SmokeBaselineError(
        `${file}: metric "${name}" must be better "lower" with no "target" — the spec budget is ` +
          'computed per run (scripts/qa/smoke-checks.ts BUDGET)',
      );
    }
  }
  return b;
}

export interface Check {
  name: string;
  verdict: Verdict;
  detail: string;
}

export interface QueryRun {
  verb: string;
  args: string[];
  ms: number;
  nonEmpty: boolean;
  /** Whether the sampled query can legitimately have no answer. */
  mayBeEmpty: boolean;
  problem: string | null;
}

/**
 * One timed step, run several times. `ms` is the median wall time, which is what the
 * budgets gate: one stalled write on a shared runner moves one sample (in 19 CI
 * runs, `sync` read 2.9x and 6.3x its usual time once while everything around it was
 * normal). It does not hide a slow machine, which moves every sample; `cpuMs` and the
 * runner's CPU are recorded beside it so that case can be told from a regression.
 */
export interface Samples {
  ms: number;
  wallMs: number[];
  cpuMs: Array<number | null>;
}

export function samplesOf(runs: Array<{ ms: number; cpuMs: number | null }>): Samples {
  const wallMs = runs.map((r) => r.ms);
  return { ms: median(wallMs), wallMs, cpuMs: runs.map((r) => r.cpuMs) };
}

/** ` (median of 3: 210 567 204; cpu 180 190 185)` — empty for a single sample. */
function spread(s: Samples): string {
  if (s.wallMs.length < 2) return '';
  const row = (v: Array<number | null>) =>
    v.map((x) => (x === null ? '?' : Math.round(x))).join(' ');
  return ` (median of ${s.wallMs.length}: ${row(s.wallMs)}; cpu ${row(s.cpuMs)})`;
}

/** The change count every sample agreed on, else the first that differs from `want`. */
export function agreed(counts: Array<number | null>, want: number): number | null {
  const odd = counts.find((c) => c !== want);
  return odd === undefined ? want : odd;
}

export interface SmokeMeasure {
  census: Record<string, LanguageCensus>;
  init: Samples & { rssKib: number | null; data: unknown; problem: string | null };
  status: { data: unknown; problem: string | null };
  noopSync: Samples & { changed: number | null; problem: string | null };
  editSync: Samples & { changed: number | null; problem: string | null };
  /** The machine's CPU model: GitHub's pool is not one kind of machine. */
  cpu: string;
  queries: QueryRun[];
  /** Problems met while sampling symbols (search / symbol calls). */
  sampleProblems: string[];
  /** Problem from the fixture with one known proven and one guessed dependent. */
  impactProblem: string | null;
}

const totals = (c: Record<string, LanguageCensus>) =>
  Object.values(c).reduce(
    (a, x) => ({ files: a.files + x.files, loc: a.loc + x.loc, bytes: a.bytes + x.bytes }),
    { files: 0, loc: 0, bytes: 0 },
  );

/** Fields a `status --json` answer should carry for QA to check rates; missing ones are gaps. */
export function statusGaps(data: unknown): string[] {
  const want: Array<[string, string[]]> = [
    ['edges', ['index', 'edges']],
    ['per-language counts', ['index', 'languages']],
    ['parse error counts', ['index', 'parse_errors']],
  ];
  return want.filter(([, path]) => at(data, ...path) === undefined).map(([name]) => name);
}

/** The first `k` items, then a count: one bad init makes every later call fail too. */
export function capList(items: string[], k: number): string {
  const head = items.slice(0, k).map((s) => (s.length > 300 ? `${s.slice(0, 300)}…` : s));
  return items.length > k ? `${head.join('; ')} (+${items.length - k} more)` : head.join('; ');
}

const n = (v: unknown) => (typeof v === 'number' ? v : null);

const pct = (x: number) => `${x >= 0 ? '+' : ''}${(x * 100).toFixed(1)}%`;

const NOTE = {
  ok: '',
  improved: ' — improved past the tolerance: re-pin',
  regressed: ' — regressed past the tolerance',
  'off target': ' — over the spec budget the pin meets',
  missing: '',
} as const;

/**
 * One macro number. With no baseline, its spec budget is the check. With one, it is
 * graded by scripts/perf/gate.ts's compare(): a regression past the pinned tolerance
 * fails, an improvement past it passes and asks for a re-pin, and the budget is a
 * hard ceiling once the pinned value meets it.
 *
 * `measured` is a number or the reason the run has none. A pinned number the run did
 * not report fails — otherwise a smoke run could exit 0 without grading it; unpinned,
 * it is a gap.
 */
function macro(
  title: string,
  metric: SmokeMetric,
  measured: number | string,
  budget: number,
  show: (v: number) => string,
  context: string,
  baseline: Baseline | null,
): Check {
  const pin = baseline?.metrics[metric];
  if (typeof measured === 'string') {
    return pin
      ? {
          name: `${title} within pinned ${show(pin.value)} ±${Math.round(pin.tolerance * 100)}%`,
          verdict: 'fail',
          detail: `not reported: ${measured}, yet ${baseline?.corpus} pins it`,
        }
      : { name: `${title} ≤ ${show(budget)}`, verdict: 'gap', detail: `not reported: ${measured}` };
  }
  if (!baseline || !pin) {
    return {
      name: `${title} ≤ ${show(budget)}`,
      verdict: measured <= budget ? 'pass' : 'fail',
      detail: `${show(measured)}${context}`,
    };
  }
  const held = pin.value <= budget;
  const [row] = compare(
    { corpus: baseline.corpus, metrics: { [metric]: measured } },
    { ...baseline, metrics: { [metric]: { ...pin, target: held ? budget : undefined } } },
  );
  if (!row || row.delta === null) {
    throw new SmokeBaselineError(`${metric}: ${measured} graded to no row`);
  }
  return {
    name: `${title} within pinned ${show(pin.value)} ±${Math.round(pin.tolerance * 100)}%`,
    verdict: row.verdict === 'ok' || row.verdict === 'improved' ? 'pass' : 'fail',
    detail:
      `${show(measured)}${context}, ${pct(row.delta)} vs ${baseline.corpus}; spec ≤ ` +
      `${show(budget)} ${measured <= budget ? 'met' : 'missed'}, ` +
      `${held ? 'a hard ceiling (the pin meets it)' : 'not a ceiling yet (the pin is over it)'}` +
      NOTE[row.verdict],
  };
}

export function evaluate(m: SmokeMeasure, baseline: Baseline | null = null): Check[] {
  const out: Check[] = [];
  const add = (name: string, ok: boolean, detail: string) =>
    out.push({ name, verdict: ok ? 'pass' : 'fail', detail });
  const t = totals(m.census);
  const mloc = t.loc / 1e6;

  const problems = [
    m.init.problem && `init: ${m.init.problem}`,
    m.status.problem && `status: ${m.status.problem}`,
    m.noopSync.problem && `sync: ${m.noopSync.problem}`,
    m.editSync.problem && `edit-sync: ${m.editSync.problem}`,
    ...m.queries.filter((q) => q.problem).map((q) => `${q.verb}: ${q.problem}`),
    ...m.sampleProblems,
  ].filter(Boolean) as string[];
  add(
    'no crash, exit codes match',
    problems.length === 0,
    capList(problems, 3) || 'all calls clean',
  );

  const files = n(at(m.init.data, 'index', 'files'));
  const symbols = n(at(m.init.data, 'index', 'symbols'));
  add(
    'indexed something',
    (files ?? 0) > 0 && (symbols ?? 0) > 0,
    `${files} files, ${symbols} symbols`,
  );

  const unparsed = n(at(m.init.data, 'index', 'unparsed'));
  const failed = n(at(m.init.data, 'index', 'failed'));
  if (files) {
    const reported = unparsed !== null && failed !== null;
    const lost = (unparsed ?? 0) + (failed ?? 0);
    add(
      `unparsed share ≤ ${BUDGET.unparsedShare * 100}%`,
      reported && lost / files <= BUDGET.unparsedShare,
      reported ? `${lost} of ${files} (${((100 * lost) / files).toFixed(1)}%)` : 'not reported',
    );
  }
  const gaps = statusGaps(m.status.data);
  out.push({
    name: 'status reports edges + per-language parse errors',
    verdict: gaps.length ? 'gap' : 'pass',
    detail: gaps.length ? `not reported: ${gaps.join(', ')}` : 'reported',
  });

  out.push(
    macro(
      'full index (8 s/MLOC)',
      'index_ms',
      m.init.ms,
      Math.max(BUDGET.indexFloorMs, BUDGET.indexMsPerMloc * mloc),
      (v) => `${Math.round(v)} ms`,
      ` for ${t.loc} LOC${spread(m.init)}`,
      baseline,
    ),
  );
  out.push(
    macro(
      'init peak RSS',
      'init_rss_mib',
      m.init.rssKib === null ? 'init reported no peak RSS' : m.init.rssKib / 1024,
      Math.max(BUDGET.rssFloorMib, BUDGET.rssMibPerMloc * mloc),
      (v) => `${Math.round(v)} MiB`,
      '',
      baseline,
    ),
  );
  const bytes = n(at(m.init.data, 'checkpoint_bytes'));
  out.push(
    macro(
      'on-disk index / source',
      'index_to_source',
      bytes === null
        ? 'init reported no checkpoint_bytes'
        : t.bytes === 0
          ? 'the census counted 0 source bytes'
          : bytes / t.bytes,
      BUDGET.indexToSource,
      (v) => `${v.toFixed(2)}×`,
      ` (${bytes} B for ${t.bytes} B of source)`,
      baseline,
    ),
  );

  add(
    `no-op sync changes 0, ≤ ${BUDGET.noopSyncMs} ms`,
    m.noopSync.changed === 0 && m.noopSync.ms <= BUDGET.noopSyncMs,
    `changed ${m.noopSync.changed}, ${Math.round(m.noopSync.ms)} ms${spread(m.noopSync)}`,
  );
  add(
    `one-file edit → sync changes 1, ≤ ${BUDGET.firstAnswerMs} ms`,
    m.editSync.changed === 1 && m.editSync.ms <= BUDGET.firstAnswerMs,
    `changed ${m.editSync.changed}, ${Math.round(m.editSync.ms)} ms${spread(m.editSync)}`,
  );

  const empty = m.queries.filter((q) => !q.nonEmpty && !q.mayBeEmpty);
  add(
    'query answers non-empty',
    m.queries.length > 0 && empty.length === 0,
    m.queries.length === 0
      ? 'no symbols sampled'
      : empty.map((q) => `${q.verb} ${q.args.join(' ')}`).join('; ') ||
          `${m.queries.length} answers`,
  );
  add(
    'default impact follows proven dependents',
    m.impactProblem === null,
    m.impactProblem ?? 'one proven dependent, one omitted guess',
  );
  const slow = m.queries.filter((q) => q.ms > BUDGET.firstAnswerMs);
  add(
    `every CLI question ≤ ${BUDGET.firstAnswerMs} ms`,
    slow.length === 0,
    slow.length
      ? `${slow.length}/${m.queries.length} over, worst ${Math.round(Math.max(...slow.map((q) => q.ms)))} ms`
      : 'all within',
  );
  return out;
}

/** The fixture's impact answer must carry one known caller and count the skipped guess. */
export function impactProbeProblem(data: unknown): string | null {
  const items = list(at(data, 'dependents'));
  const names = items.map((item) => at(item, 'name'));
  if (items.length !== 1 || names[0] !== 'proven' || at(items[0], 'heuristic') !== false)
    return `expected only the proven dependent; got ${JSON.stringify(names)}`;
  const uncertain = at(data, 'uncertain');
  return uncertain === 1 ? null : `expected one omitted guess; got ${String(uncertain)}`;
}

/** Whether `data` (one verb's answer) carries anything. */
export function answered(verb: string, data: unknown): boolean {
  const len = (...k: string[]) => {
    const v = at(data, ...k);
    return Array.isArray(v) ? v.length : 0;
  };
  switch (verb) {
    case 'search':
      return len('hits') > 0;
    case 'symbol':
      return len('symbols') > 0;
    case 'relations':
      return len('incoming') + len('outgoing') > 0;
    case 'impact':
      return len('dependents') > 0;
    case 'path':
      return at(data, 'found') === true;
    default:
      return data !== undefined;
  }
}
