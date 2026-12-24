/**
 * The SCIP decoder behind `bin/qa scip`: reads only the fields scoring needs
 * (scip.proto v0.10: Index.metadata=1, documents=2; Metadata.project_root=3;
 * Document.relative_path=1, occurrences=2, symbols=3, position_encoding=6;
 * Occurrence.range=1, symbol=2, symbol_roles=3, single_line_range=8, multi_line_range=9;
 * SymbolInformation.symbol=1, relationships=4; Relationship.symbol=1, is_implementation=3)
 * and skips the rest by wire type.
 */
import { realpathSync } from 'node:fs';
import { isAbsolute, posix, relative, sep } from 'node:path';
import { fileURLToPath } from 'node:url';

import { QaError } from './lib/stats.ts';

export type Encoding = 'utf-8' | 'utf-16' | 'utf-32';
/** A document's `position_encoding`; `unspecified` when the indexer left it unset. */
export type DocEncoding = Encoding | 'unspecified';

export interface Occurrence {
  line: number;
  character: number;
  /** Where the range ends on `line`; null when it ends on a later one. */
  end: number | null;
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
  /** What a symbol implements or overrides, where the indexer says it. */
  implementations?: Map<string, string[]>;
}

// scip.proto PositionEncoding: 0 unspecified, 1 UTF-8, 2 UTF-16, 3 UTF-32 code units.
const ENCODINGS: Record<number, DocEncoding> = {
  0: 'unspecified',
  1: 'utf-8',
  2: 'utf-16',
  3: 'utf-32',
};

/**
 * The one encoding to negotiate with ulsp for `docs`. scip.proto calls unspecified
 * ambiguous: it is read as UTF-16 (scip-python is a TypeScript program) unless the
 * manifest row says what its indexer counts (scip-ruby: UTF-8 bytes).
 */
export function lspEncoding(docs: ScipDocument[], unspecified: Encoding = 'utf-16'): Encoding {
  const all = new Set(docs.map((d) => (d.encoding === 'unspecified' ? unspecified : d.encoding)));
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

/**
 * SingleLineRange {line, start, end} (3 fields) or MultiLineRange {line, start, end line,
 * end} (4), in `range`'s order. proto3 omits a zero, so an absent field reads as 0.
 */
function typedRange(r: Reader, size: 3 | 4): number[] {
  const range = new Array<number>(size).fill(0);
  r.fields((field, wire) => {
    if (wire !== 0 || field > size) return false;
    range[field - 1] = r.varint();
    return true;
  });
  return range;
}

function occurrence(r: Reader): Occurrence {
  const range: number[] = [];
  let typed: number[] | undefined;
  let symbol = '';
  let roles = 0;
  r.fields((field, wire) => {
    if (field === 1 && wire === 2) {
      const p = r.sub();
      while (!p.done) range.push(p.varint());
    } else if (field === 1 && wire === 0) range.push(r.varint());
    else if ((field === 8 || field === 9) && wire === 2)
      typed = typedRange(r.sub(), field === 8 ? 3 : 4);
    else if (field === 2 && wire === 2) symbol = r.string();
    else if (field === 3 && wire === 0) roles = r.varint();
    else return false;
    return true;
  });
  if (!typed && range.length !== 3 && range.length !== 4)
    throw new QaError(`SCIP occurrence of ${symbol} has a ${range.length}-element range`);
  const [line, character, third, fourth] = (typed ?? range) as [number, number, number, number?];
  const end = fourth === undefined ? third : third === line ? fourth : null;
  return { line, character, end, symbol, roles };
}

/** Adds to `all` what one SymbolInformation says its symbol implements. */
function implementations(r: Reader, all: Map<string, string[]>): void {
  let symbol = '';
  const targets: string[] = [];
  r.fields((field, wire) => {
    if (wire !== 2) return false;
    if (field === 1) symbol = r.string();
    else if (field === 4) {
      let target = '';
      let implementation = false;
      const relation = r.sub();
      relation.fields((f, w) => {
        if (f === 1 && w === 2) target = relation.string();
        else if (f === 3 && w === 0) implementation = relation.varint() !== 0;
        else return false;
        return true;
      });
      if (implementation) targets.push(target);
    } else return false;
    return true;
  });
  if (targets.length > 0) all.set(symbol, [...(all.get(symbol) ?? []), ...targets]);
}

function document(r: Reader, implemented: Map<string, string[]>): ScipDocument {
  const d: ScipDocument = { path: '', encoding: 'unspecified', occurrences: [] };
  r.fields((field, wire) => {
    if (field === 1 && wire === 2) d.path = r.string();
    else if (field === 2 && wire === 2) d.occurrences.push(occurrence(r.sub()));
    else if (field === 3 && wire === 2) implementations(r.sub(), implemented);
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
  const implemented = new Map<string, string[]>();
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
    } else if (field === 2) out.documents.push(document(r.sub(), implemented));
    else return false;
    return true;
  });
  if (implemented.size > 0) out.implementations = implemented;
  return out;
}

/**
 * Paths relative to `root` instead of the index's project root (an indexer run on
 * a subdirectory, e.g. scip-python's `--target-only`, writes paths below it).
 */
export function inside(root: string, path: string): string {
  const rel = relative(root, path);
  if (rel === '..' || rel.startsWith(`..${sep}`) || isAbsolute(rel))
    throw new QaError(`SCIP path ${path} is outside ${root}`);
  return rel;
}

export function repoPath(path: string): boolean {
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
