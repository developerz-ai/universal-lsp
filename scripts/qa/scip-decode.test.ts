import { describe, expect, it } from 'bun:test';
import { mkdirSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { scratchDir } from '../lib/scratch.ts';
import {
  decodeScip,
  lspEncoding,
  rebase,
  type ScipDocument,
  type ScipIndex,
} from './scip-decode.ts';

/** A tiny protobuf writer: just the wire types the SCIP subset uses. */
const varint = (n: number): number[] => {
  const out: number[] = [];
  let v = n >>> 0;
  while (v >= 0x80) {
    out.push((v & 0x7f) | 0x80);
    v >>>= 7;
  }
  out.push(v);
  return out;
};
const tag = (field: number, wire: number) => varint((field << 3) | wire);
const bytes = (field: number, body: number[]) => [
  ...tag(field, 2),
  ...varint(body.length),
  ...body,
];
const str = (field: number, s: string) => bytes(field, [...new TextEncoder().encode(s)]);
const int = (field: number, n: number) => [...tag(field, 0), ...varint(n)];
const packed = (field: number, ns: number[]) => bytes(field, ns.flatMap(varint));

const occ = (range: number[], symbol: string, roles?: number) => [
  ...packed(1, range),
  ...str(2, symbol),
  ...(roles === undefined ? [] : int(3, roles)),
];
const doc = (path: string, occs: number[][], extra: number[] = []) => [
  ...str(1, path),
  ...occs.flatMap((o) => bytes(2, o)),
  ...extra,
];
const index = (docs: number[][], extra: number[] = []) =>
  new Uint8Array([...extra, ...docs.flatMap((d) => bytes(2, d))]);

const DEF = 'scip-python python fastapi 0.1 `fastapi.app`/App#';

describe('decodeScip', () => {
  it('reads documents, occurrences, 3- and 4-element ranges and roles', () => {
    const idx = decodeScip(
      index([doc('fastapi/app.py', [occ([4, 6, 9], DEF, 1), occ([10, 2, 12, 3], DEF)], int(6, 2))]),
    );
    expect(idx.documents).toHaveLength(1);
    const d = idx.documents[0];
    expect(d?.path).toBe('fastapi/app.py');
    expect(d?.encoding).toBe('utf-16');
    expect(d?.occurrences).toEqual([
      { line: 4, character: 6, end: 9, symbol: DEF, roles: 1 },
      { line: 10, character: 2, end: null, symbol: DEF, roles: 0 },
    ]);
  });

  it('reads what a symbol implements, and no other relation', () => {
    const relation = (symbol: string, flag: number) =>
      bytes(4, [...str(1, symbol), ...int(flag, 1)]);
    const symbols = bytes(3, [...str(1, 'B#m().'), ...relation('A#m().', 3), ...relation('x', 2)]);
    const read = decodeScip(index([doc('a.py', [], symbols), doc('b.py', [], symbols)]));
    expect(read.implementations).toEqual(new Map([['B#m().', ['A#m().', 'A#m().']]]));
    expect(decodeScip(index([doc('a.py', [])])).implementations).toBeUndefined();
  });

  it('reads the project root the document paths are relative to', () => {
    const meta = bytes(1, [...int(1, 0), ...str(3, 'file:///tmp/x/fastapi')]);
    expect(decodeScip(index([], meta)).projectRoot).toBe('file:///tmp/x/fastapi');
  });

  it('skips fields it does not know, of every wire type', () => {
    const unknown = [
      ...int(15, 7), // varint
      ...tag(14, 1),
      ...[1, 2, 3, 4, 5, 6, 7, 8], // fixed64
      ...str(13, 'metadata'), // length-delimited
      ...tag(12, 5),
      ...[1, 2, 3, 4], // fixed32
    ];
    const idx = decodeScip(index([doc('a.py', [occ([0, 0, 1], DEF, 1)], unknown)], unknown));
    expect(idx.documents[0]?.occurrences).toHaveLength(1);
    expect(idx.documents[0]?.encoding).toBe('unspecified'); // field 6 absent
  });

  it('throws naming the offset on truncated input', () => {
    const whole = index([doc('a.py', [occ([0, 0, 1], DEF, 1)])]);
    expect(() => decodeScip(whole.slice(0, whole.length - 3))).toThrow(/offset \d+/);
  });

  // scip.proto v0.10 deprecates `range`; scip-go 0.2 and scip-java 0.14 write only
  // the typed forms. proto3 omits a zero, so an absent field reads as 0.
  it('reads the typed single- and multi-line ranges, which win over `range`', () => {
    const typed = (field: number, ns: number[]) =>
      bytes(
        field,
        ns.flatMap((n, i) => (n === 0 ? [] : int(i + 1, n))),
      );
    const at = (range: number[]) => [...range, ...str(2, DEF), ...int(3, 1)];
    const idx = decodeScip(
      index([
        doc('a.go', [
          at(typed(8, [4, 6, 9])),
          at(typed(8, [0, 0, 3])),
          at(typed(9, [10, 2, 12, 3])),
          at([...packed(1, [1, 1, 2]), ...typed(8, [7, 5, 6])]),
        ]),
      ]),
    );
    expect(idx.documents[0]?.occurrences.map((o) => [o.line, o.character, o.end])).toEqual([
      [4, 6, 9],
      [0, 0, 3],
      [10, 2, null],
      [7, 5, 6],
    ]);
  });

  it('refuses a malformed range', () => {
    expect(() => decodeScip(index([doc('a.py', [occ([0, 1], DEF, 1)])]))).toThrow(/range/);
  });
});

const sample: ScipIndex = {
  documents: ['pkg/a.py', 'pkg/b.py'].map((path) => ({
    path,
    encoding: 'utf-16',
    occurrences: [],
  })),
};

describe('lspEncoding', () => {
  const d = (encoding: ScipDocument['encoding']): ScipDocument => ({
    path: 'a.py',
    encoding,
    occurrences: [],
  });
  it('reads unspecified as UTF-16 and refuses a mix', () => {
    expect(lspEncoding([d('unspecified'), d('utf-16')])).toBe('utf-16');
    expect(lspEncoding([d('utf-8')])).toBe('utf-8');
    expect(() => lspEncoding([d('utf-8'), d('unspecified')])).toThrow(/utf-8 \+ utf-16/);
  });
  // scip-ruby counts UTF-8 bytes and leaves the field unset.
  it("reads unspecified as the manifest row's encoding, never overriding a stated one", () => {
    expect(lspEncoding([d('unspecified')], 'utf-8')).toBe('utf-8');
    expect(lspEncoding([d('utf-16')], 'utf-8')).toBe('utf-16');
  });
});

describe('rebase', () => {
  it('requires corpus-relative document names with or without project metadata', () => {
    const documents = [
      { ...(sample.documents[0] as ScipDocument), path: join(tmpdir(), 'absolute.py') },
    ];
    expect(() => rebase({ documents }, tmpdir())).toThrow(/Invalid SCIP document path/);
    expect(() =>
      rebase({ documents, projectRoot: pathToFileURL(tmpdir()).href }, tmpdir()),
    ).toThrow(/Invalid SCIP document path/);
  });

  it('prefixes paths with the project root below the tree, and refuses one outside it', () => {
    const root = scratchDir('scip-rebase-').dir;
    try {
      mkdirSync(join(root, 'pkg'));
      const idx = { ...sample, projectRoot: pathToFileURL(join(root, 'pkg')).href };
      expect(rebase(idx, root).documents.map((d) => d.path)).toEqual([
        'pkg/pkg/a.py',
        'pkg/pkg/b.py',
      ]);
      expect(rebase(sample, root)).toBe(sample);
      expect(() => rebase({ ...sample, projectRoot: pathToFileURL(tmpdir()).href }, root)).toThrow(
        /outside/,
      );
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});
