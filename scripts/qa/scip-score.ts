/**
 * Scoring for `bin/qa scip` (scripts/qa/scip.ts): SCIP ground truth (every
 * in-repo global definition site and its references), ulsp's answers measured
 * against it, the baseline gate and the per-kind table. Pure.
 */
import { fnv1a } from './lib/stats.ts';
import { writtenAt } from './scip-cxx.ts';
import type { ScipDocument, ScipIndex } from './scip-decode.ts';
import type { EdgeScore, EdgeScores } from './scip-edges.ts';
import { push, type ScipText } from './scip-text.ts';

type Occurrence = ScipDocument['occurrences'][number];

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
  symbol: string;
  /**
   * Every definition site of the symbol. One frozen list per symbol, shared by all its
   * references (no copy each).
   */
  defs: readonly Location[];
  /**
   * Those of every symbol the index has at this very place, `defs` among them: an answer
   * naming any of them is right, except the place itself (`names`). scip-clang files all that a macro's expansion names where
   * the macro is written, 27 symbols at an `EXPECT_EQ`, and one answer cannot name them all.
   */
  place: readonly Location[];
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
  /** References dropped as no question: the index has a definition there and none elsewhere. */
  leftOut: number;
}

/**
 * In-repo global definitions and their references; locals and external symbols dropped, and
 * the references with nothing to go to, such as Ruby's `@app = app`, which defines `@app`.
 */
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
  let leftOut = 0;
  for (const d of idx.documents) {
    const sitesAt = placesOf(d, shared);
    for (const o of d.occurrences) {
      const sites = shared.get(o.symbol);
      if (!sites || o.roles & DEFINITION) continue;
      const ref = {
        path: d.path,
        line: o.line,
        character: o.character,
        symbol: o.symbol,
        defs: sites,
        place: sitesAt(o) ?? sites,
        kind: symbolKind(o.symbol),
      };
      if (ref.place.some((site) => key(site) !== key(ref))) references.push(ref);
      else leftOut++;
    }
  }
  return { definitions: [...defs.values()].flat(), references, leftOut };
}

/**
 * The sites of all symbols `d` has at the start of an occurrence, its locals too; null where
 * it has one alone. One frozen list per place.
 */
function placesOf(
  d: ScipDocument,
  shared: ReadonlyMap<string, readonly Location[]>,
): (o: Occurrence) => readonly Location[] | null {
  const at = (o: Occurrence) => `${o.line}:${o.character}`;
  const symbols = new Map<string, Set<string>>();
  const locals = new Map<string, Location[]>();
  for (const o of d.occurrences) {
    symbols.set(at(o), (symbols.get(at(o)) ?? new Set()).add(o.symbol));
    if (o.symbol.startsWith('local ') && o.roles & DEFINITION)
      push(locals, o.symbol, { path: d.path, line: o.line, character: o.character });
  }
  const places = new Map<string, readonly Location[]>();
  return (o) => {
    const here = symbols.get(at(o)) as Set<string>;
    if (here.size === 1) return null;
    let sites = places.get(at(o));
    if (!sites) {
      sites = Object.freeze([...here].flatMap((s) => shared.get(s) ?? locals.get(s) ?? []));
      places.set(at(o), sites);
    }
    return sites;
  };
}

/**
 * Whether the answer names one of `sites`, other than the place it was asked from: pointing
 * back there says nothing, whatever the index defines at it. ulsp once answered 145 of
 * hono's tags with the tag.
 */
const names = (sites: readonly Location[], { ref, answers }: Answers['references'][number]) =>
  sites.some((d) => key(d) !== key(ref) && answers.includes(key(d)));

/** Whether ulsp's answer names a definition of a symbol the index has where it was asked. */
export const answered = (a: Answers['references'][number]) => names(a.ref.place, a);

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
  /** Of `references.matched`: the answer names another symbol the index has at the place. */
  byPlace: number;
  /**
   * C++: the references whose own name is written where they are, each held to its own
   * target. The rest is code a macro writes or an operator implies, where `references`
   * says little of an answer to a name. Null for every other indexer.
   */
  atName: Metric | null;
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

const ownTarget = (a: Answers['references'][number]) => names(a.ref.defs, a);

function atName(asked: Answers['references'], scip: ScipText): Metric | null {
  if (!asked.some((a) => a.ref.symbol.startsWith('cxx '))) return null;
  const named = asked.filter((a) => writtenAt(a.ref, scip));
  const got = named.filter((a) => a.answers.length > 0).length;
  return metric(named.length, got, named.filter(ownTarget).length);
}

export function score(truth: Truth, answers: Answers, scip: ScipText): Scores {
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
  let byPlace = 0;
  for (const a of answers.references) {
    const hit = answered(a);
    if (hit && !ownTarget(a)) byPlace++;
    bump('all', a.answers.length > 0, hit);
    bump(a.ref.kind, a.answers.length > 0, hit);
  }
  const of = (k: SymbolKind | 'all') => metric(...(counts.get(k) ?? [0, 0, 0]));
  const byKind: Scores['byKind'] = {};
  for (const k of counts.keys()) if (k !== 'all') byKind[k] = of(k);
  return {
    definitions: metric(want.size, got.size, defMatched),
    references: of('all'),
    byPlace,
    atName: atName(answers.references, scip),
    byKind,
    definitionsByKind,
  };
}

/** Every sampled reference ulsp did not answer with its own SCIP target. */
export function missedRefs(
  answers: Pick<Answers, 'references'>,
): Array<{ at: string; want: string; got: string[] }> {
  return answers.references.flatMap(({ ref, answers: got }) => {
    return answered({ ref, answers: got })
      ? []
      : [{ at: key(ref), want: ref.defs.map(key).join(' | '), got }];
  });
}

/** Sources in scope the indexer skipped, and documents it wrote outside the scope. */
export interface Coverage {
  omitted: string[];
  extra: string[];
}

const PARTS = ['definitions', 'references'] as const;
const METRICS = ['recall', 'precision'] as const;

export type Baseline = Record<(typeof PARTS)[number], Record<(typeof METRICS)[number], number>> & {
  /** The --refs sample the numbers were measured on: the gate compares like with like. */
  refs: number;
  /**
   * Certain-edge precision (scip-edges.ts), raw and adjusted, and how many of those edges
   * SCIP confirms, by raw's rule. `noOpinion`, C++ alone: the share of them it says nothing
   * of, right or wrong.
   */
  certain: { raw: number; adjusted: number; confirmed?: number; noOpinion?: number };
  /** C++ alone: the references at their own name (Scores.atName). */
  atName?: Record<(typeof METRICS)[number], number>;
  /** The document coverage they were measured on; absent when the index covered the scope exactly. */
  coverage?: Coverage;
};
const TOLERANCE = 0.01;
/** Plan 101: certain-edge precision per language, held as a floor once a baseline meets it. */
export const CERTAIN_TARGET = 0.95;

/**
 * C++ is held to this instead: of the certain edges scip-clang has an opinion on, the share
 * it confirms. It says nothing of code that depends on a template's parameters, nor mostly of
 * a macro no file uses, and `adjusted` counts all of that wrong: of fmt's 878 wrong edges
 * SCIP contradicted 28. Read by hand: docs/engine/scip-samples.md.
 */
export const OPINION_FLOOR = 0.99;

const floor3 = (v: number) => Math.floor(v * 1000) / 1000;
const round3 = (v: number) => Math.round(v * 1000) / 1000;

/** The share of the certain edges SCIP has no opinion on; null where that is not measured. */
export function noOpinion({ raw, opinion }: EdgeScores['certain']): number | null {
  return opinion && (raw.judged === 0 ? 0 : 1 - opinion.judged / raw.judged);
}

/** Every gated number as [name, measured, pinned]. */
function gated(s: Scores, e: EdgeScores, base: Baseline): Array<[string, number, number]> {
  return [
    ...PARTS.flatMap((part) =>
      METRICS.map((m): [string, number, number] => [`${part}.${m}`, s[part][m], base[part][m]]),
    ),
    ...(s.atName && base.atName
      ? METRICS.map((m): [string, number, number] => [
          `atName.${m}`,
          (s.atName as Metric)[m],
          (base.atName as Metric)[m],
        ])
      : []),
    ['certain.raw', e.certain.raw.precision, base.certain.raw],
    ['certain.adjusted', e.certain.adjusted.precision, base.certain.adjusted],
  ];
}

/** This run as a baseline entry. Rounded down, so recording a run never outbids it. */
export function baselineEntry(s: Scores, e: EdgeScores, coverage: Coverage): Baseline {
  const silent = noOpinion(e.certain);
  const of = ({ recall, precision }: Metric) => ({
    recall: floor3(recall),
    precision: floor3(precision),
  });
  return {
    refs: s.references.truth,
    ...(coverage.omitted.length || coverage.extra.length ? { coverage } : {}),
    definitions: of(s.definitions),
    references: of(s.references),
    ...(s.atName ? { atName: of(s.atName) } : {}),
    certain: {
      raw: floor3(e.certain.raw.precision),
      adjusted: floor3(e.certain.adjusted.precision),
      confirmed: e.certain.raw.right,
      ...(silent === null ? {} : { noOpinion: round3(silent) }),
    },
  };
}

/** The paths `now` gained or lost against `was`, for one kind of coverage. */
function moved(kind: keyof Coverage, now: Coverage, was: Coverage): string[] {
  const added = now[kind].filter((p) => !was[kind].includes(p));
  const gone = was[kind].filter((p) => !now[kind].includes(p));
  if (added.length + gone.length === 0) return [];
  const show = (sign: string, paths: string[]) => paths.slice(0, 5).map((p) => `${sign}${p}`);
  return [
    `${kind} documents changed (${added.length} new, ${gone.length} gone): ` +
      `${[...show('+', added), ...show('-', gone)].join(', ')}. The truth set moved, so the ` +
      `baseline does not apply: find out why before re-recording ${BASELINE}`,
  ];
}

/**
 * Fewer certain edges that SCIP confirms, by more than one per cent. Precision does not see a
 * proof become a guess: an edge that is no longer certain is no longer judged.
 */
function confirmedGate(right: number, was: number | undefined): string[] {
  if (was === undefined)
    return [`certain.confirmed has no baseline: record ${right} in ${BASELINE}`];
  if (right >= was * (1 - TOLERANCE)) return [];
  return [
    `certain.confirmed ${right} is below the baseline ${was} by more than one per cent: SCIP ` +
      `confirmed ${was - right} more edges as certain then. Each is a guess now, or gone: find ` +
      `out why; lower ${BASELINE} only with a reason in the PR`,
  ];
}

/**
 * C++: too many certain edges SCIP contradicts, or more than one point more of them that it
 * says nothing of. The second keeps the first honest: an edge it is silent on is not judged,
 * so a wrong one shows only as more silence.
 */
function opinionGate(certain: EdgeScores['certain'], said: EdgeScore, base: Baseline): string[] {
  const out: string[] = [];
  if (said.precision < OPINION_FLOOR)
    out.push(
      `certain.opinion ${said.precision.toFixed(4)} is under the ${OPINION_FLOOR} floor: SCIP has ` +
        `another symbol for ${said.judged - said.right} certain edges (--explain lists them)`,
    );
  const silent = noOpinion(certain) as number;
  const was = base.certain.noOpinion;
  if (was === undefined)
    out.push(`certain.noOpinion has no baseline: record ${round3(silent)} in ${BASELINE}`);
  else if (silent > was + TOLERANCE)
    out.push(
      `certain.noOpinion ${silent.toFixed(3)} is above the baseline ${was.toFixed(3)} by more than ` +
        'one point: SCIP says nothing of the new edges, right or wrong. Read a sample of them ' +
        `(docs/engine/scip-samples.md) before raising it in ${BASELINE}`,
    );
  return out;
}

/**
 * What keeps this run from passing; [] passes. No baseline is a failure of its own,
 * never a pass. Otherwise: a truth set that moved, a sample of another size (the one
 * actually scored, `s.references.truth`, not the --refs asked for: an index with
 * fewer references yields a smaller sample), a metric more than one point below, fewer
 * certain edges confirmed, or certain-edge precision back under a target the baseline meets (C++: `opinionGate`).
 */
export function gate(
  s: Scores,
  e: EdgeScores,
  coverage: Coverage,
  base: Baseline | null,
): string[] {
  if (!base) return [`no baseline: nothing to gate against. Record the entry above in ${BASELINE}`];
  const was = base.coverage ?? { omitted: [], extra: [] };
  const out = [...moved('omitted', coverage, was), ...moved('extra', coverage, was)];
  const scored = s.references.truth;
  if (scored !== base.refs)
    return [
      ...out,
      `scored ${scored} references, the baseline ${base.refs}: not comparable, so not gated. ` +
        `Run with --refs ${base.refs} on an index with at least that many to gate against ${BASELINE}`,
    ];
  for (const [name, now, pinned] of gated(s, e, base))
    if (now < pinned - TOLERANCE)
      out.push(
        `${name} ${now.toFixed(3)} is below the baseline ${pinned.toFixed(3)} by more than one ` +
          `point: find the regression (--explain ranks the causes); lower ${BASELINE} only with ` +
          'a reason in the PR',
      );
  out.push(...confirmedGate(e.certain.raw.right, base.certain.confirmed));
  if (s.atName && !base.atName)
    out.push(`atName has no baseline: record what this run prints in ${BASELINE}`);
  if (e.certain.opinion) return [...out, ...opinionGate(e.certain, e.certain.opinion, base)];
  const adjusted = e.certain.adjusted.precision;
  if (base.certain.adjusted >= CERTAIN_TARGET && adjusted < CERTAIN_TARGET)
    out.push(
      `certain.adjusted ${adjusted.toFixed(3)} is under the ${CERTAIN_TARGET} target the baseline meets`,
    );
  return out;
}

/**
 * Metrics more than one point above the baseline. Not a failure, but a baseline left
 * behind gates nothing: fastapi's once sat 66 points under what it measured.
 */
export function improvements(s: Scores, e: EdgeScores, base: Baseline): string[] {
  const raise = (name: string, now: string, pinned: string) =>
    `${name} ${now} is above the baseline ${pinned}: raise it in ${BASELINE}, or a regression ` +
    'back to it passes';
  const { right } = e.certain.raw;
  const { confirmed = right } = base.certain;
  return [
    ...gated(s, e, base)
      .filter(([, now, pinned]) => now > pinned + TOLERANCE)
      .map(([name, now, pinned]) => raise(name, now.toFixed(3), pinned.toFixed(3))),
    ...(right > confirmed * (1 + TOLERANCE)
      ? [raise('certain.confirmed', `${right}`, `${confirmed}`)]
      : []),
  ];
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
