/**
 * What a smoke run must show, as pure functions over its measurements. Budgets come
 * from docs/engine/performance.md (spec §13); each check names the row it enforces.
 * The three macro budgets are aspirations no CI-fetchable corpus meets yet, so with
 * a known repo name they are gated against that repo's pinned smoke baseline instead
 * (the regression approach of scripts/perf/gate.ts). Without a name, the spec floors
 * still apply.
 *
 * Three verdicts: `pass`, `fail` (a defect or a missed budget) and `gap` (the engine
 * does not report the number yet, so nothing can be checked — itself a finding).
 */
import { at } from './lib/ulsp.ts';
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
  /** Files the indexer saw but did not parse, as a share of those it changed. */
  unparsedShare: 0.05,
} as const;

/**
 * Macro budgets are pinned per repo because the spec targets are unmet on every
 * corpus CI can fetch (docs/engine/performance.md, "Targets, honestly"). Values are
 * re-derived from a release smoke on the target hardware; the reference fixture
 * lives in `scripts/qa/smoke.test.ts`. A new repo is gated by the spec floors until
 * it gets a pin here.
 */
export const BASELINES = {
  fastapi: {
    indexMs: 1478,
    rssMib: 147,
    indexToSource: 9612861 / 3913625,
    tolerance: 0.25,
  },
  ripgrep: {
    indexMs: 777,
    rssMib: 115,
    indexToSource: 2642514 / 1698728,
    tolerance: 0.25,
  },
} as const;

export type BaselineRepo = keyof typeof BASELINES;

const hasBaseline = (repo: string | undefined): repo is BaselineRepo =>
  repo !== undefined && Object.prototype.hasOwnProperty.call(BASELINES, repo);

export type Verdict = 'pass' | 'fail' | 'gap';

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
  /** Whether an empty answer is acceptable for this query (`path` may find none). */
  mayBeEmpty: boolean;
  problem: string | null;
}

export interface SmokeMeasure {
  census: Record<string, LanguageCensus>;
  init: { ms: number; rssKib: number | null; data: unknown; problem: string | null };
  status: { data: unknown; problem: string | null };
  noopSync: { ms: number; changed: number | null; problem: string | null };
  editSync: { ms: number; changed: number | null; problem: string | null };
  queries: QueryRun[];
  /** Problems met while sampling symbols (search / symbol calls). */
  sampleProblems: string[];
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

/** `repo` selects a pinned baseline; omitted means the spec budgets apply. */
export function evaluate(m: SmokeMeasure, repo?: BaselineRepo): Check[] {
  const baseline = hasBaseline(repo) ? BASELINES[repo] : undefined;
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

  const changed = n(at(m.init.data, 'changed'));
  const parsed = n(at(m.init.data, 'parsed'));
  if (changed && parsed !== null) {
    const share = (changed - parsed) / changed;
    add(
      `unparsed share ≤ ${BUDGET.unparsedShare * 100}%`,
      share <= BUDGET.unparsedShare,
      `${changed - parsed} of ${changed} (${(share * 100).toFixed(1)}%)`,
    );
  }
  const gaps = statusGaps(m.status.data);
  out.push({
    name: 'status reports edges + per-language parse errors',
    verdict: gaps.length ? 'gap' : 'pass',
    detail: gaps.length ? `not reported: ${gaps.join(', ')}` : 'reported',
  });

  const indexBudget = baseline
    ? baseline.indexMs * (1 + baseline.tolerance)
    : Math.max(BUDGET.indexFloorMs, BUDGET.indexMsPerMloc * mloc);
  add(
    baseline
      ? `full index ≤ ${Math.round(indexBudget)} ms (${repo} baseline +${baseline.tolerance * 100}%)`
      : `full index ≤ ${Math.round(indexBudget)} ms (8 s/MLOC)`,
    m.init.ms <= indexBudget,
    `${Math.round(m.init.ms)} ms for ${t.loc} LOC`,
  );
  if (m.init.rssKib !== null) {
    const rssBudget = baseline
      ? baseline.rssMib * (1 + baseline.tolerance)
      : Math.max(BUDGET.rssFloorMib, BUDGET.rssMibPerMloc * mloc);
    add(
      baseline
        ? `init peak RSS ≤ ${Math.round(rssBudget)} MiB (${repo} baseline +${baseline.tolerance * 100}%)`
        : `init peak RSS ≤ ${Math.round(rssBudget)} MiB`,
      m.init.rssKib / 1024 <= rssBudget,
      `${Math.round(m.init.rssKib / 1024)} MiB`,
    );
  }
  const bytes = n(at(m.init.data, 'checkpoint_bytes'));
  if (bytes !== null && t.bytes > 0) {
    const ratioBudget = baseline
      ? baseline.indexToSource * (1 + baseline.tolerance)
      : BUDGET.indexToSource;
    add(
      baseline
        ? `on-disk index ≤ ${ratioBudget.toFixed(2)}× source (${repo} baseline +${baseline.tolerance * 100}%)`
        : `on-disk index ≤ ${BUDGET.indexToSource}× source`,
      bytes <= ratioBudget * t.bytes,
      `${(bytes / t.bytes).toFixed(2)}× (${bytes} B for ${t.bytes} B of source)`,
    );
  }

  add(
    `no-op sync changes 0, ≤ ${BUDGET.noopSyncMs} ms`,
    m.noopSync.changed === 0 && m.noopSync.ms <= BUDGET.noopSyncMs,
    `changed ${m.noopSync.changed}, ${Math.round(m.noopSync.ms)} ms`,
  );
  add(
    `one-file edit → sync changes 1, ≤ ${BUDGET.firstAnswerMs} ms`,
    m.editSync.changed === 1 && m.editSync.ms <= BUDGET.firstAnswerMs,
    `changed ${m.editSync.changed}, ${Math.round(m.editSync.ms)} ms`,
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
