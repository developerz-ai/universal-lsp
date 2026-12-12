/**
 * Scoring for `bin/qa scip` (scripts/qa/scip.ts): SCIP ground truth (every
 * in-repo global definition site and its references), ulsp's answers measured
 * against it, the baseline gate and the per-kind table. Pure.
 */
import { fnv1a } from './lib/stats.ts';
import type { ScipIndex } from './scip.ts';

/** scip.proto SymbolRole.Definition. */
const DEFINITION = 0x1;

export const BASELINE = 'tests/corpus/scip/baseline.json';

/**
 * A definition site: where its name starts. The column matters: a function and
 * its parameter often share a line, and naming one must not credit the other.
 */
export interface Location {
  path: string;
  line: number;
  character: number;
}
export interface TruthRef {
  path: string;
  line: number;
  character: number;
  /**
   * Every definition site of the symbol: an answer naming any of them is right.
   * One frozen list per symbol, shared by all its references (no copy each).
   */
  defs: readonly Location[];
  kind: SymbolKind;
}

export type SymbolKind =
  | 'type'
  | 'function'
  | 'term'
  | 'parameter'
  | 'type-parameter'
  | 'namespace'
  | 'other';

/** The kind of a SCIP symbol, from its last descriptor's suffix (scip.proto §Symbol). */
export function symbolKind(symbol: string): SymbolKind {
  if (symbol.endsWith(').') || symbol.endsWith('().')) return 'function';
  if (symbol.endsWith(')')) return 'parameter';
  if (symbol.endsWith(']')) return 'type-parameter';
  if (symbol.endsWith('#')) return 'type';
  if (symbol.endsWith('.')) return 'term';
  if (symbol.endsWith('/')) return 'namespace';
  return 'other';
}
export interface Truth {
  definitions: Array<Location & { kind: SymbolKind }>;
  references: TruthRef[];
}

/** In-repo global definitions and their references; locals and external symbols dropped. */
export function groundTruth(idx: ScipIndex): Truth {
  // Every distinct site per symbol: a symbol defined twice has two true definitions.
  const defs = new Map<string, Array<Location & { kind: SymbolKind }>>();
  for (const d of idx.documents)
    for (const o of d.occurrences) {
      if (!(o.roles & DEFINITION) || o.symbol.startsWith('local ')) continue;
      const sites = defs.get(o.symbol) ?? [];
      if (!sites.some((x) => x.path === d.path && x.line === o.line && x.character === o.character))
        sites.push({
          path: d.path,
          line: o.line,
          character: o.character,
          kind: symbolKind(o.symbol),
        });
      defs.set(o.symbol, sites);
    }
  // One immutable site list per symbol, made once: references point at it.
  const shared = new Map<string, readonly Location[]>();
  for (const [symbol, sites] of defs)
    shared.set(
      symbol,
      Object.freeze(
        sites.map(({ path, line, character }) => Object.freeze({ path, line, character })),
      ),
    );
  const references: TruthRef[] = [];
  for (const d of idx.documents)
    for (const o of d.occurrences) {
      const sites = shared.get(o.symbol);
      if (sites && !(o.roles & DEFINITION))
        references.push({
          path: d.path,
          line: o.line,
          character: o.character,
          defs: sites,
          kind: symbolKind(o.symbol),
        });
    }
  return { definitions: [...defs.values()].flat(), references };
}

export interface Answers {
  /** `path:line:character` (the name's start) of each definition ulsp reports in the files SCIP indexed. */
  definitions: string[];
  /**
   * ulsp's definition answers (`path:line:character`; a location outside the scratch
   * tree keeps its full URI, so it matches nothing) at each sampled reference, paired
   * with that reference: two SCIP symbols can start at one position, so a
   * position is not a key.
   */
  references: Array<{ ref: TruthRef; answers: string[] }>;
}

export interface Metric {
  truth: number;
  answered: number;
  matched: number;
  recall: number;
  precision: number;
}
export interface Scores {
  definitions: Metric;
  references: Metric;
  /** References split by the kind of symbol they name: where the misses are. */
  byKind: Partial<Record<SymbolKind, Metric>>;
  /** Definition recall by kind, per site (ulsp's answers carry no SCIP kind, so no precision). */
  definitionsByKind: Partial<Record<SymbolKind, { truth: number; matched: number }>>;
}

const ratio = (a: number, b: number) => (b === 0 ? 0 : a / b);
const metric = (truth: number, answered: number, matched: number): Metric => ({
  truth,
  answered,
  matched,
  recall: ratio(matched, truth),
  precision: ratio(matched, answered),
});
const key = (l: Location) => `${l.path}:${l.line}:${l.character}`;

export function score(truth: Truth, answers: Answers): Scores {
  const want = new Set(truth.definitions.map(key));
  const got = new Set(answers.definitions);
  const defMatched = [...got].filter((k) => want.has(k)).length;
  const definitionsByKind: Scores['definitionsByKind'] = {};
  const seen = new Set<string>();
  for (const d of truth.definitions) {
    // A site counts once per kind, and only an answer naming that site credits
    // it: f() and its parameter on one line are two sites.
    if (seen.has(`${d.kind} ${key(d)}`)) continue;
    seen.add(`${d.kind} ${key(d)}`);
    const c = definitionsByKind[d.kind] ?? { truth: 0, matched: 0 };
    definitionsByKind[d.kind] = {
      truth: c.truth + 1,
      matched: c.matched + (got.has(key(d)) ? 1 : 0),
    };
  }
  const counts = new Map<SymbolKind | 'all', [number, number, number]>();
  const bump = (k: SymbolKind | 'all', answered: boolean, matched: boolean) => {
    const c = counts.get(k) ?? [0, 0, 0];
    counts.set(k, [c[0] + 1, c[1] + (answered ? 1 : 0), c[2] + (matched ? 1 : 0)]);
  };
  for (const a of answers.references) {
    const t = a.ref;
    const hit = t.defs.some((d) => a.answers.includes(key(d)));
    bump('all', a.answers.length > 0, hit);
    bump(t.kind, a.answers.length > 0, hit);
  }
  const of = (k: SymbolKind | 'all') => metric(...(counts.get(k) ?? [0, 0, 0]));
  const byKind: Scores['byKind'] = {};
  for (const k of counts.keys()) if (k !== 'all') byKind[k] = of(k);
  return {
    definitions: metric(want.size, got.size, defMatched),
    references: of('all'),
    byKind,
    definitionsByKind,
  };
}

/** Every sampled reference ulsp did not answer with its own SCIP target. */
export function missedRefs(
  answers: Pick<Answers, 'references'>,
): Array<{ at: string; want: string; got: string[] }> {
  return answers.references.flatMap(({ ref, answers: got }) => {
    const want = ref.defs.map(key);
    return want.some((w) => got.includes(w))
      ? []
      : [{ at: `${ref.path}:${ref.line}:${ref.character}`, want: want.join(' | '), got }];
  });
}

export type Baseline = Record<
  'definitions' | 'references',
  { recall: number; precision: number }
> & {
  /** The --refs sample the numbers were measured on: the gate compares like with like. */
  refs: number;
};
const TOLERANCE = 0.01;

/**
 * A line per metric more than one point below its baseline; [] passes. The
 * sample size is the one actually scored (`s.references.truth`), not the
 * --refs asked for: an index with fewer references yields a smaller sample.
 */
export function gate(s: Scores, base: Baseline): string[] {
  const scored = s.references.truth;
  if (scored !== base.refs)
    return [
      `scored ${scored} references, the baseline ${base.refs}: not comparable, so not gated. ` +
        `Run with --refs ${base.refs} on an index with at least that many to gate against ${BASELINE}`,
    ];
  const out: string[] = [];
  for (const part of ['definitions', 'references'] as const)
    for (const m of ['recall', 'precision'] as const) {
      const now = s[part][m];
      const was = base[part][m];
      if (now < was - TOLERANCE)
        out.push(
          `${part}.${m} ${now.toFixed(3)} is below the baseline ${was.toFixed(3)} by more ` +
            'than one point: find the regression (the JSON lists the misses); lower ' +
            'tests/corpus/scip/baseline.json only with a reason in the PR',
        );
    }
  return out;
}

/** One table row per kind seen in definitions or references: a kind with only one side still shows. */
export function kindRows(s: Scores): Array<[string, number, string, number, string, string]> {
  const pct = (v: number) => `${(v * 100).toFixed(1)}%`;
  const kinds = [
    ...new Set([...Object.keys(s.definitionsByKind), ...Object.keys(s.byKind)]),
  ].sort() as SymbolKind[];
  return kinds.map((k) => {
    const d = s.definitionsByKind[k];
    const r = s.byKind[k];
    return [
      k,
      d?.truth ?? 0,
      d ? pct(ratio(d.matched, d.truth)) : '—',
      r?.truth ?? 0,
      r ? pct(r.recall) : '—',
      r ? pct(r.precision) : '—',
    ];
  });
}

/** The first `n` references in a seed-stable order: two runs ask the same questions. */
export function sampleRefs(refs: TruthRef[], n: number): TruthRef[] {
  const k = (r: TruthRef) => fnv1a(`${r.path}:${r.line}:${r.character}`);
  return [...refs].sort((a, b) => k(a) - k(b)).slice(0, n);
}
