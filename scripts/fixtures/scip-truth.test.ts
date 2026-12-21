import { describe, expect, test } from 'bun:test';
import { decode, truth } from './scip-truth.ts';

// A minimal protobuf writer: just enough to hand-build a SCIP index.
function varint(n: number): number[] {
  const out: number[] = [];
  do {
    let b = n % 128;
    n = Math.floor(n / 128);
    if (n > 0) b |= 0x80;
    out.push(b);
  } while (n > 0);
  return out;
}

function bytesField(field: number, body: number[]): number[] {
  return [...varint((field << 3) + 2), ...varint(body.length), ...body];
}

function str(field: number, s: string): number[] {
  return bytesField(field, [...new TextEncoder().encode(s)]);
}

function occ(range: number[], symbol: string, roles: number): number[] {
  return [
    ...bytesField(1, range.flatMap(varint)),
    ...str(2, symbol),
    ...(roles === 0 ? [] : [...varint(3 << 3), ...varint(roles)]),
  ];
}

function index(docs: Array<[string, number[][]]>): Uint8Array {
  const out: number[] = [...str(1, 'metadata is skipped')];
  for (const [path, occurrences] of docs) {
    out.push(...bytesField(2, [...str(1, path), ...occurrences.flatMap((o) => bytesField(2, o))]));
  }
  return new Uint8Array(out);
}

describe('scip-truth', () => {
  test('pairs each reference with its definition, across documents', () => {
    const scip = index([
      [
        'src/store.ts',
        [
          occ([0, 13, 18], 'npm . . src/store.ts/Store#', 1),
          occ([1, 2, 5], 'npm . . Store#get().', 1),
        ],
      ],
      [
        'src/app.ts',
        [
          occ([3, 4, 7], 'npm . . Store#get().', 0),
          occ([2, 10, 15], 'npm . . src/store.ts/Store#', 0),
          occ([5, 0, 5], 'npm external lib/', 0), // defined nowhere in the index
        ],
      ],
    ]);
    const docs = decode(scip);
    expect(docs.map((d) => d.path)).toEqual(['src/store.ts', 'src/app.ts']);
    expect(truth(docs)).toEqual([
      'src/app.ts\t2\t10\tsrc/store.ts\t0\t13',
      'src/app.ts\t3\t4\tsrc/store.ts\t1\t2',
    ]);
  });

  test('a local symbol is unique per document only', () => {
    const scip = index([
      ['a.ts', [occ([0, 6, 7], 'local 0', 1), occ([1, 0, 1], 'local 0', 0)]],
      ['b.ts', [occ([4, 6, 7], 'local 0', 1), occ([5, 0, 1], 'local 0', 0)]],
    ]);
    expect(truth(decode(scip))).toEqual(['a.ts\t1\t0\ta.ts\t0\t6', 'b.ts\t5\t0\tb.ts\t4\t6']);
  });

  // scip.proto v0.10: scip-java 0.14 writes `single_line_range` (8) or
  // `multi_line_range` (9), each a message whose zero fields are omitted.
  test('reads the typed ranges newer indexers write', () => {
    const typed = (field: number, values: number[], symbol: string, roles: number) => [
      ...bytesField(
        field,
        values.flatMap((v, i) => (v === 0 ? [] : [...varint((i + 1) << 3), ...varint(v)])),
      ),
      ...str(2, symbol),
      ...(roles === 0 ? [] : [...varint(3 << 3), ...varint(roles)]),
    ];
    const scip = index([
      ['A.java', [typed(8, [0, 13, 18], 'Store#', 1), typed(9, [2, 4, 3, 1], 'Store#get().', 1)]],
      ['B.java', [typed(8, [5, 0, 5], 'Store#', 0), typed(8, [6, 9, 12], 'Store#get().', 0)]],
    ]);
    expect(truth(decode(scip))).toEqual([
      'B.java\t5\t0\tA.java\t0\t13',
      'B.java\t6\t9\tA.java\t2\t4',
    ]);
  });

  test('a truncated index fails loudly', () => {
    const scip = index([['a.ts', [occ([0, 6, 7], 'local 0', 1)]]]);
    expect(() => decode(scip.subarray(0, scip.length - 3))).toThrow(/past/);
  });
});
