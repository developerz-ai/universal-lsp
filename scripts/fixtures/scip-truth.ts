#!/usr/bin/env bun
/**
 * Ground truth for resolution precision (plan 101 slices 10 and 20): reads a
 * SCIP index a compiler-backed indexer produced and writes, for every
 * reference whose symbol the index defines, where the reference is and where
 * its definition is. DEV-TIME ONLY: the engine never runs an indexer — SCIP
 * files are test data (CLAUDE.md: no external processes at runtime), and the
 * suites read the checked-in `.tsv`.
 *
 *   cp -r <project> /tmp/p && cd /tmp/p
 *   npx @sourcegraph/scip-typescript@0.3.15 index --infer-tsconfig --output index.scip
 *   bun run scripts/fixtures/scip-truth.ts /tmp/p/index.scip > <project>/_scip.tsv
 *
 * Output, one reference per line, 0-based lines and UTF-16 columns as SCIP
 * gives them, sorted: `ref_path ref_line ref_col def_path def_line def_col`
 * (tab-separated).
 */
import { readFileSync } from 'node:fs';

interface Occurrence {
  line: number;
  column: number;
  symbol: string;
  definition: boolean;
}

export interface Document {
  path: string;
  occurrences: Occurrence[];
}

/** A protobuf reader for the few SCIP fields this needs. */
class Reader {
  pos = 0;
  constructor(
    private readonly bytes: Uint8Array,
    private readonly end = bytes.length,
  ) {}

  more(): boolean {
    return this.pos < this.end;
  }

  varint(): number {
    let out = 0;
    let shift = 0;
    for (;;) {
      if (this.pos >= this.end) {
        throw new Error(`scip-truth: varint runs past the end at byte ${this.pos}`);
      }
      const b = this.bytes[this.pos++] as number;
      out += (b & 0x7f) * 2 ** shift;
      if ((b & 0x80) === 0) {
        return out;
      }
      shift += 7;
    }
  }

  /** The body of a length-delimited field, as a reader over it. */
  sub(): Reader {
    const length = this.varint();
    const r = new Reader(this.bytes, this.pos + length);
    r.pos = this.pos;
    this.pos += length;
    if (this.pos > this.end) {
      throw new Error(`scip-truth: a field of ${length} bytes runs past its message`);
    }
    return r;
  }

  string(): string {
    const r = this.sub();
    return new TextDecoder().decode(this.bytes.subarray(r.pos, r.end));
  }

  skip(wire: number): void {
    if (wire === 0) this.varint();
    else if (wire === 1) this.pos += 8;
    else if (wire === 2) this.sub();
    else if (wire === 5) this.pos += 4;
    else throw new Error(`scip-truth: wire type ${wire} is not one SCIP uses`);
  }
}

/**
 * SingleLineRange {line, start, end} or MultiLineRange {line, start, end line, end}: their
 * first two fields are where the occurrence starts. proto3 omits a zero: absent reads 0.
 */
function typedRange(r: Reader): number[] {
  const range = [0, 0, 0, 0];
  while (r.more()) {
    const key = r.varint();
    const field = Math.floor(key / 8);
    if (key % 8 === 0 && field >= 1 && field <= 4) range[field - 1] = r.varint();
    else r.skip(key % 8);
  }
  return range;
}

// scip.proto: Index.documents = 2; Document.relative_path = 1,
// occurrences = 2; Occurrence.range = 1 (packed int32), symbol = 2,
// symbol_roles = 3 (bit 0x1: Definition), single_line_range = 8 and
// multi_line_range = 9 (v0.10, instead of `range`).
function occurrence(r: Reader): Occurrence {
  let range: number[] = [];
  let symbol = '';
  let roles = 0;
  while (r.more()) {
    const key = r.varint();
    const field = Math.floor(key / 8);
    const wire = key % 8;
    if (field === 1 && wire === 2) {
      const packed = r.sub();
      while (packed.more()) range.push(packed.varint());
    } else if (field === 1 && wire === 0) {
      range.push(r.varint());
    } else if ((field === 8 || field === 9) && wire === 2) {
      range = typedRange(r.sub());
    } else if (field === 2 && wire === 2) {
      symbol = r.string();
    } else if (field === 3 && wire === 0) {
      roles = r.varint();
    } else {
      r.skip(wire);
    }
  }
  if (range.length < 3) {
    throw new Error(`scip-truth: an occurrence of ${symbol} has a range of ${range.length} ints`);
  }
  return {
    line: range[0] as number,
    column: range[1] as number,
    symbol,
    definition: (roles & 1) !== 0,
  };
}

export function decode(bytes: Uint8Array): Document[] {
  const index = new Reader(bytes);
  const docs: Document[] = [];
  while (index.more()) {
    const key = index.varint();
    if (key !== (2 << 3) + 2) {
      index.skip(key % 8);
      continue;
    }
    const d = index.sub();
    const doc: Document = { path: '', occurrences: [] };
    while (d.more()) {
      const k = d.varint();
      if (k === (1 << 3) + 2) doc.path = d.string();
      else if (k === (2 << 3) + 2) doc.occurrences.push(occurrence(d.sub()));
      else d.skip(k % 8);
    }
    docs.push(doc);
  }
  return docs;
}

/** Every reference to a symbol the index defines, with its definition. */
export function truth(docs: Document[]): string[] {
  const defs = new Map<string, string>();
  for (const doc of docs) {
    for (const o of doc.occurrences) {
      // A `local N` symbol is unique per document only.
      const key = o.symbol.startsWith('local ') ? `${doc.path}#${o.symbol}` : o.symbol;
      if (o.definition && o.symbol !== '' && !defs.has(key)) {
        defs.set(key, `${doc.path}\t${o.line}\t${o.column}`);
      }
    }
  }
  const out: string[] = [];
  for (const doc of docs) {
    for (const o of doc.occurrences) {
      const key = o.symbol.startsWith('local ') ? `${doc.path}#${o.symbol}` : o.symbol;
      const def = defs.get(key);
      if (!o.definition && def !== undefined) {
        out.push(`${doc.path}\t${o.line}\t${o.column}\t${def}`);
      }
    }
  }
  return [...new Set(out)].sort();
}

if (import.meta.main) {
  const file = process.argv[2];
  if (file === undefined) {
    console.error('usage: bun run scripts/fixtures/scip-truth.ts <index.scip>');
    process.exit(2);
  }
  const lines = truth(decode(readFileSync(file)));
  process.stdout.write(lines.length === 0 ? '' : `${lines.join('\n')}\n`);
}
