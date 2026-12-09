/**
 * `bin/qa scip <repo> [--refs N]` — definition and reference accuracy against a
 * SCIP index produced offline by the language's compiler-grade indexer (plan 101
 * slice 22 §Ground truth, slice 10's accuracy harness).
 *
 *   ground truth  SCIP global symbols defined in the repo (locals and externals
 *                 dropped), and every non-definition occurrence of them
 *   definitions   ulsp's `textDocument/documentSymbol` name starts vs SCIP's, by
 *                 site (path, line, column): one per symbol, even on a shared line
 *   references    ulsp's `textDocument/definition` at each reference's start lands
 *                 on a SCIP definition site of that symbol (path, line, column)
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
import { devNull } from 'node:os';
import { isAbsolute, join, posix, relative, sep } from 'node:path';
import { fileURLToPath } from 'node:url';

import { run } from '../lib/cmd.ts';
import { ok, step, warn } from '../lib/log.ts';
import { resolveTarget } from './corpus.ts';
import { loadManifest } from './corpus-manifest.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { REPO_ROOT, reportDir, Scratch, writeReport } from './lib/paths.ts';
import { timed } from './lib/proc.ts';
import { QaError } from './lib/stats.ts';
import { markdownTable } from './lib/table.ts';
import { languageOf, snapshotTree } from './lib/workspace.ts';
import { ask } from './lsp/ask.ts';
import {
  BASELINE,
  type Baseline,
  gate,
  groundTruth,
  kindRows,
  missedRefs,
  type Scores,
  sampleRefs,
  score,
} from './scip-score.ts';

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
function inside(root: string, path: string): string {
  const rel = relative(root, path);
  if (rel === '..' || rel.startsWith(`..${sep}`) || isAbsolute(rel))
    throw new QaError(`SCIP path ${path} is outside ${root}`);
  return rel;
}

function repoPath(path: string): boolean {
  return (
    !/[\\:\0]/.test(path) && path.split('/').every((part) => part && part !== '.' && part !== '..')
  );
}

export function rebase(idx: ScipIndex, root: string): ScipIndex {
  const prefix = idx.projectRoot
    ? inside(realpathSync(root), realpathSync(fileURLToPath(idx.projectRoot)))
        .split(sep)
        .join('/')
    : '';
  for (const doc of idx.documents) {
    if (!repoPath(doc.path))
      throw new QaError(`Invalid SCIP document path ${JSON.stringify(doc.path)}`);
  }
  if (!prefix) return idx;
  return {
    ...idx,
    documents: idx.documents.map((d) => ({ ...d, path: posix.join(prefix, d.path) })),
  };
}

/** Every source in the pinned scope must be indexed exactly once before scoring. */
export function assertDocumentCoverage(
  idx: ScipIndex,
  root: string,
  files: readonly string[],
  args: readonly string[],
  languages: readonly string[],
): void {
  const scopeFlag = args.indexOf('--target-only');
  const scope = scopeFlag === -1 ? '' : args[scopeFlag + 1];
  if (scope === undefined || (scopeFlag !== -1 && !repoPath(scope)))
    throw new QaError('Invalid --target-only path in the pinned SCIP indexer arguments');
  const expected = new Set(
    files.filter(
      (path) =>
        (!scope || path === scope || path.startsWith(`${scope}/`)) &&
        (languages.includes(languageOf(path) ?? '') ||
          (path.endsWith('.pyi') && languages.includes('python'))),
    ),
  );
  if (expected.size === 0) throw new QaError('No source documents match the pinned SCIP scope');
  const base = realpathSync(root);
  for (const { path } of idx.documents) {
    if (!expected.delete(path)) throw new QaError(`Unexpected or duplicate SCIP document ${path}`);
    inside(base, realpathSync(join(base, path)));
  }
  if (expected.size)
    throw new QaError(
      `SCIP index omitted ${expected.size} expected source document(s): ${[...expected].slice(0, 5).join(', ')}`,
    );
}

// ---------------------------------------------------------------- driver

const TIMEOUT_MS = 20 * 60_000;

/** Git inherited from a hook can refer to the caller's checkout. */
export function scipGitOverrides(env: Record<string, string | undefined>) {
  return {
    ...Object.fromEntries(
      Object.keys(env)
        .filter((key) => key.toUpperCase().startsWith('GIT_'))
        .map((key) => [key, undefined]),
    ),
    GIT_CONFIG_GLOBAL: devNull,
    GIT_CONFIG_NOSYSTEM: '1',
    GIT_CONFIG_COUNT: '1',
    GIT_CONFIG_KEY_0: 'core.excludesFile',
    GIT_CONFIG_VALUE_0: devNull,
  };
}

export async function prepareScipRepository(root: string, env = process.env) {
  for (const argv of [
    ['git', 'init', '-q', '--template='],
    ['git', 'add', '-A'],
    [
      'git',
      '-c',
      'user.email=qa@localhost',
      '-c',
      'user.name=qa',
      '-c',
      `core.hooksPath=${join(root, '.git', 'disabled-hooks')}`,
      'commit',
      '--no-gpg-sign',
      '-qm',
      'qa',
    ],
  ]) {
    const r = await run(argv, root, { ...env, ...scipGitOverrides(env) });
    if (r.code !== 0) throw new QaError(`\`${argv.join(' ')}\` failed: ${r.stderr.trim()}`);
  }
}

/** Run the pinned indexer in a scratch Git repo, as required by scip-python. */
async function index(root: string, scratch: string, spec: { indexer: string; args: string[] }) {
  await prepareScipRepository(root);
  const out = join(scratch, 'index.scip');
  const t = await timed(['npx', '-y', spec.indexer, ...spec.args, '--output', out], {
    cwd: root,
    env: scipGitOverrides(process.env),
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
  if (!name || p.positional.length !== 1) throw new QaError('usage: bin/qa scip <repo> [--refs N]');
  const row = (await loadManifest()).repos.find((r) => r.name === name);
  if (!row?.scip) throw new QaError(`${name}: no \`scip\` indexer pinned on its manifest row`);
  const target = await resolveTarget(name);
  using scratch = new Scratch(`scip-${name}`);
  const tree = await snapshotTree(target.root, join(scratch.dir, 'repo'), target.subdir);

  step(`${name}: ${row.scip.indexer}`);
  const { index: idx, ms: indexMs } = await index(tree.root, scratch.dir, row.scip);
  assertDocumentCoverage(idx, tree.root, tree.files, row.scip.args, row.languages);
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
    missedRefs: missedRefs(answers),
  };
  const out = join(reportDir(new Date()), `scip-${name}.json`);
  writeReport(out, report);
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
        kindRows(scores),
      ),
  );
  for (const g of report.gate) warn(g);
  if (report.gate.length) return 1;
  ok(`within one point of the baseline; report: ${out}`);
  return 0;
}
