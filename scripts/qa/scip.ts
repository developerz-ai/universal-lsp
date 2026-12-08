/**
 * `bin/qa scip <repo> [--refs N]` — definition and reference accuracy against a
 * SCIP index produced offline by the language's compiler-grade indexer (plan 101
 * slice 22 §Ground truth, slice 10's accuracy harness).
 *
 *   ground truth  SCIP global symbols defined in the repo (locals and externals
 *                 dropped), and every non-definition occurrence of them
 *   definitions   ulsp's `textDocument/documentSymbol` lines vs SCIP's, by path+line
 *   references    ulsp's `textDocument/definition` at each reference's start lands
 *                 on the SCIP definition's path+line
 *
 * DEV-TIME / NIGHTLY ONLY: the indexer is fetched by `npx` at the version pinned on
 * the manifest row (`scip`), never a build or runtime dependency. The numbers are
 * gated against `tests/corpus/scip/baseline.json`: more than one point below fails.
 *
 * The decoder reads only the SCIP fields used here (scip.proto: Index.metadata=1,
 * documents=2; Metadata.project_root=3; Document.relative_path=1, occurrences=2,
 * position_encoding=6; Occurrence.range=1, symbol=2, symbol_roles=3) and skips the
 * rest by wire type.
 */
import { realpathSync } from 'node:fs';
import { join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';

import { run } from '../lib/cmd.ts';
import { ok, step, warn } from '../lib/log.ts';
import { resolveTarget } from './corpus.ts';
import { loadManifest } from './corpus-manifest.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { REPO_ROOT, reportDir, Scratch } from './lib/paths.ts';
import { timed } from './lib/proc.ts';
import { fnv1a, QaError } from './lib/stats.ts';
import { markdownTable } from './lib/table.ts';
import { snapshotTree } from './lib/workspace.ts';
import { ask } from './lsp/ask.ts';

// ---------------------------------------------------------------- decoding

export type Encoding = 'utf-8' | 'utf-16' | 'utf-32';
/** A document's `position_encoding`; `unspecified` when the indexer left it unset. */
export type DocEncoding = Encoding | 'unspecified';

export interface Occurrence {
  line: number;
  character: number;
  symbol: string;
  roles: number;
}

export interface ScipDocument {
  path: string;
  encoding: DocEncoding;
  occurrences: Occurrence[];
}

export interface ScipIndex {
  /** Metadata.project_root (a file URI): documents' paths are relative to it. */
  projectRoot?: string;
  documents: ScipDocument[];
}

const DEFINITION = 0x1;
// scip.proto PositionEncoding: 0 unspecified, 1 UTF-8, 2 UTF-16, 3 UTF-32 code units.
const ENCODINGS: Record<number, DocEncoding> = {
  0: 'unspecified',
  1: 'utf-8',
  2: 'utf-16',
  3: 'utf-32',
};

/**
 * The one encoding to negotiate with ulsp for `docs`. Unspecified is read as
 * UTF-16: scip.proto calls it ambiguous, and the indexers that leave it unset
 * (scip-python, scip-typescript) are TypeScript programs counting UTF-16 units.
 */
export function lspEncoding(docs: ScipDocument[]): Encoding {
  const all = new Set(docs.map((d) => (d.encoding === 'unspecified' ? 'utf-16' : d.encoding)));
  if (all.size !== 1) throw new QaError(`SCIP documents use ${[...all].join(' + ')} positions`);
  return [...all][0] as Encoding;
}

class Reader {
  pos: number;
  constructor(
    readonly buf: Uint8Array,
    readonly start = 0,
    readonly end = buf.length,
  ) {
    this.pos = start;
  }
  get done(): boolean {
    return this.pos >= this.end;
  }
  private need(n: number): void {
    if (this.pos + n > this.end)
      throw new QaError(`SCIP index truncated at offset ${this.pos} (needs ${n} more bytes)`);
  }
  varint(): number {
    let result = 0;
    let shift = 0;
    for (;;) {
      this.need(1);
      const b = this.buf[this.pos++] as number;
      result += (b & 0x7f) * 2 ** shift;
      if ((b & 0x80) === 0) return result;
      shift += 7;
      if (shift > 63) throw new QaError(`SCIP varint too long at offset ${this.pos}`);
    }
  }
  sub(): Reader {
    const len = this.varint();
    this.need(len);
    const r = new Reader(this.buf, this.pos, this.pos + len);
    this.pos += len;
    return r;
  }
  string(): string {
    const r = this.sub();
    return new TextDecoder().decode(this.buf.subarray(r.start, r.end));
  }
  skip(wire: number): void {
    if (wire === 0) {
      this.varint();
    } else if (wire === 2) {
      this.sub();
    } else if (wire === 1 || wire === 5) {
      const n = wire === 1 ? 8 : 4;
      this.need(n);
      this.pos += n;
    } else {
      throw new QaError(`SCIP wire type ${wire} unsupported at offset ${this.pos}`);
    }
  }
  /** Each field of this message: `on` reads the ones it knows, the rest are skipped. */
  fields(on: (field: number, wire: number) => boolean): void {
    while (!this.done) {
      const key = this.varint();
      const field = Math.floor(key / 8);
      const wire = key & 7;
      if (!on(field, wire)) this.skip(wire);
    }
  }
}

function occurrence(r: Reader): Occurrence {
  let range: number[] = [];
  let symbol = '';
  let roles = 0;
  r.fields((field, wire) => {
    if (field === 1 && wire === 2) {
      const p = r.sub();
      while (!p.done) range.push(p.varint());
    } else if (field === 1 && wire === 0) range.push(r.varint());
    else if (field === 2 && wire === 2) symbol = r.string();
    else if (field === 3 && wire === 0) roles = r.varint();
    else return false;
    return true;
  });
  if (range.length !== 3 && range.length !== 4)
    throw new QaError(`SCIP occurrence of ${symbol} has a ${range.length}-element range`);
  range = range.slice(0, 2);
  return { line: range[0] as number, character: range[1] as number, symbol, roles };
}

function document(r: Reader): ScipDocument {
  const d: ScipDocument = { path: '', encoding: 'unspecified', occurrences: [] };
  r.fields((field, wire) => {
    if (field === 1 && wire === 2) d.path = r.string();
    else if (field === 2 && wire === 2) d.occurrences.push(occurrence(r.sub()));
    else if (field === 6 && wire === 0) {
      const e = r.varint();
      const enc = ENCODINGS[e];
      if (!enc) throw new QaError(`SCIP document ${d.path}: unknown position_encoding ${e}`);
      d.encoding = enc;
    } else return false;
    return true;
  });
  return d;
}

export function decodeScip(buf: Uint8Array): ScipIndex {
  const out: ScipIndex = { documents: [] };
  const r = new Reader(buf);
  r.fields((field, wire) => {
    if (wire !== 2) return false;
    if (field === 1) {
      const m = r.sub();
      m.fields((f, w) => {
        if (f !== 3 || w !== 2) return false;
        out.projectRoot = m.string();
        return true;
      });
    } else if (field === 2) out.documents.push(document(r.sub()));
    else return false;
    return true;
  });
  return out;
}

/**
 * Paths relative to `root` instead of the index's project root (an indexer run on
 * a subdirectory, e.g. scip-python's `--target-only`, writes paths below it).
 */
export function rebase(idx: ScipIndex, root: string): ScipIndex {
  if (!idx.projectRoot) return idx;
  const prefix = relative(realpathSync(root), realpathSync(fileURLToPath(idx.projectRoot)));
  if (prefix.startsWith('..'))
    throw new QaError(`SCIP project root ${idx.projectRoot} is outside ${root}`);
  return {
    ...idx,
    documents: idx.documents.map((d) => ({ ...d, path: prefix ? join(prefix, d.path) : d.path })),
  };
}

// ---------------------------------------------------------------- scoring

export interface Location {
  path: string;
  line: number;
}
export interface TruthRef {
  path: string;
  line: number;
  character: number;
  def: Location;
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
  const defs = new Map<string, Location & { kind: SymbolKind }>();
  for (const d of idx.documents)
    for (const o of d.occurrences)
      if (o.roles & DEFINITION && !o.symbol.startsWith('local ') && !defs.has(o.symbol))
        defs.set(o.symbol, { path: d.path, line: o.line, kind: symbolKind(o.symbol) });
  const references: TruthRef[] = [];
  for (const d of idx.documents)
    for (const o of d.occurrences) {
      const def = defs.get(o.symbol);
      if (def && !(o.roles & DEFINITION))
        references.push({
          path: d.path,
          line: o.line,
          character: o.character,
          def,
          kind: symbolKind(o.symbol),
        });
    }
  return { definitions: [...defs.values()], references };
}

export interface Answers {
  /** `path:line` of each definition ulsp reports in the files SCIP indexed. */
  definitions: string[];
  /** ulsp's definition answers (`path:line`) at each sampled reference. */
  references: Array<{ path: string; line: number; character: number; answers: string[] }>;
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
  /** Definition recall by kind (ulsp's answers carry no SCIP kind, so no precision). */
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
const key = (l: Location) => `${l.path}:${l.line}`;

export function score(truth: Truth, answers: Answers): Scores {
  const want = new Set(truth.definitions.map(key));
  const got = new Set(answers.definitions);
  const defMatched = [...got].filter((k) => want.has(k)).length;
  const definitionsByKind: Scores['definitionsByKind'] = {};
  const seen = new Set<string>();
  for (const d of truth.definitions) {
    if (seen.has(key(d))) continue; // several symbols on one line count once, as in `want`
    seen.add(key(d));
    const c = definitionsByKind[d.kind] ?? { truth: 0, matched: 0 };
    definitionsByKind[d.kind] = {
      truth: c.truth + 1,
      matched: c.matched + (got.has(key(d)) ? 1 : 0),
    };
  }
  const byPos = new Map(truth.references.map((r) => [`${r.path}:${r.line}:${r.character}`, r]));
  const counts = new Map<SymbolKind | 'all', [number, number, number]>();
  const bump = (k: SymbolKind | 'all', answered: boolean, matched: boolean) => {
    const c = counts.get(k) ?? [0, 0, 0];
    counts.set(k, [c[0] + 1, c[1] + (answered ? 1 : 0), c[2] + (matched ? 1 : 0)]);
  };
  for (const a of answers.references) {
    const t = byPos.get(`${a.path}:${a.line}:${a.character}`);
    if (!t) throw new QaError(`answer for ${a.path}:${a.line}:${a.character} matches no reference`);
    const hit = a.answers.includes(key(t.def));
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

export type Baseline = Record<'definitions' | 'references', { recall: number; precision: number }>;
const TOLERANCE = 0.01;

/** A line per metric more than one point below its baseline; [] passes. */
export function gate(s: Scores, base: Baseline): string[] {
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

/** The first `n` references in a seed-stable order: two runs ask the same questions. */
export function sampleRefs(refs: TruthRef[], n: number): TruthRef[] {
  const k = (r: TruthRef) => fnv1a(`${r.path}:${r.line}:${r.character}`);
  return [...refs].sort((a, b) => k(a) - k(b)).slice(0, n);
}

// ---------------------------------------------------------------- driver

export const BASELINE = 'tests/corpus/scip/baseline.json';
const TIMEOUT_MS = 20 * 60_000;

/** Run the pinned indexer in `root` (a scratch copy, made a git repo: scip-python needs one). */
async function index(root: string, scratch: string, spec: { indexer: string; args: string[] }) {
  for (const argv of [
    ['git', 'init', '-q'],
    ['git', 'add', '-A'],
    ['git', '-c', 'user.email=qa@localhost', '-c', 'user.name=qa', 'commit', '-qm', 'qa'],
  ]) {
    const r = await run(argv, root);
    if (r.code !== 0) throw new QaError(`\`${argv.join(' ')}\` failed: ${r.stderr.trim()}`);
  }
  const out = join(scratch, 'index.scip');
  const t = await timed(['npx', '-y', spec.indexer, ...spec.args, '--output', out], {
    cwd: root,
    scratch,
    timeoutMs: TIMEOUT_MS,
  });
  const file = Bun.file(out);
  if (t.code !== 0 || !(await file.exists()))
    throw new QaError(`${spec.indexer} failed (exit ${t.code}): ${t.stderr.trim().slice(-400)}`);
  return { index: rebase(decodeScip(new Uint8Array(await file.arrayBuffer())), root), ms: t.ms };
}

export interface ScipReport {
  repo: string;
  indexer: string;
  encoding: Encoding;
  documents: number;
  indexMs: number;
  askMs: number;
  scores: Scores;
  gate: string[];
  missedRefs: Array<{ at: string; want: string; got: string[] }>;
}

export async function scipMain(argv: string[]): Promise<number> {
  const p = parseArgs(argv, ['--refs']);
  const n = intFlag(p, '--refs', 2000);
  const name = p.positional[0];
  if (!name) throw new QaError('usage: bin/qa scip <repo> [--refs N]');
  const row = (await loadManifest()).repos.find((r) => r.name === name);
  if (!row?.scip) throw new QaError(`${name}: no \`scip\` indexer pinned on its manifest row`);
  const target = await resolveTarget(name);
  using scratch = new Scratch(`scip-${name}`);
  const tree = await snapshotTree(target.root, join(scratch.dir, 'repo'), target.subdir);

  step(`${name}: ${row.scip.indexer}`);
  const { index: idx, ms: indexMs } = await index(tree.root, scratch.dir, row.scip);
  const truth = groundTruth(idx);
  const refs = sampleRefs(truth.references, n);
  step(`${name}: ${idx.documents.length} documents, asking ulsp about ${refs.length} references`);
  const started = performance.now();
  const answers = await ask(tree.root, scratch.cacheHome, idx, refs);
  const askMs = performance.now() - started;
  const scores = score(truth, answers);

  const baselines = (await Bun.file(join(REPO_ROOT, BASELINE)).json()) as Record<string, Baseline>;
  const base = baselines[name];
  const report: ScipReport = {
    repo: name,
    indexer: row.scip.indexer,
    encoding: answers.encoding,
    documents: idx.documents.length,
    indexMs,
    askMs,
    scores,
    gate: base ? gate(scores, base) : [`no baseline for ${name} in ${BASELINE}`],
    missedRefs: answers.references.flatMap((a) => {
      const t = refs.find(
        (r) => r.path === a.path && r.line === a.line && r.character === a.character,
      );
      const want = t ? `${t.def.path}:${t.def.line}` : '?';
      return a.answers.includes(want)
        ? []
        : [{ at: `${a.path}:${a.line}:${a.character}`, want, got: a.answers }];
    }),
  };
  const out = join(reportDir(new Date()), `scip-${name}.json`);
  await Bun.write(out, `${JSON.stringify(report, null, 2)}\n`);
  const pct = (v: number) => `${(v * 100).toFixed(1)}%`;
  console.log(
    `\n**scip — ${name}** (${row.scip.indexer}, ${answers.encoding}, ${idx.documents.length} documents)\n\n` +
      markdownTable(
        ['', 'truth', 'answered', 'matched', 'recall', 'precision'],
        (['definitions', 'references'] as const).map((k) => {
          const m = scores[k];
          return [k, m.truth, m.answered, m.matched, pct(m.recall), pct(m.precision)];
        }),
      ) +
      '\n\nBy symbol kind (definition recall; reference recall / precision):\n\n' +
      markdownTable(
        ['kind', 'defs', 'def recall', 'refs', 'ref recall', 'ref precision'],
        Object.entries(scores.definitionsByKind).map(([k, d]) => {
          const r = scores.byKind[k as SymbolKind];
          return [
            k,
            d.truth,
            pct(d.matched / d.truth),
            r?.truth ?? 0,
            r ? pct(r.recall) : '—',
            r ? pct(r.precision) : '—',
          ];
        }),
      ),
  );
  for (const g of report.gate) warn(g);
  if (report.gate.length) return 1;
  ok(`within one point of the baseline; report: ${out}`);
  return 0;
}
