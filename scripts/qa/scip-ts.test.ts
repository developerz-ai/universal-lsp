import { expect, it } from 'bun:test';

import type { ScipIndex } from './scip-decode.ts';
import { scoreEdges } from './scip-edges.ts';
import { ScipText } from './scip-text.ts';
import { declarationKind, directMember, tokens } from './scip-ts.ts';

const occ = (line: number, character: number, symbol: string, roles: number, end: number) => ({
  line,
  character,
  end,
  symbol,
  roles,
});
const doc = (path: string, occurrences: ReturnType<typeof occ>[]) => ({
  path,
  encoding: 'utf-16' as const,
  occurrences,
});
const node = (id: number, kind: string, name: string, path: string, line: number, end = line) => ({
  id,
  kind,
  name,
  path,
  line,
  end_line: end,
});
const reads = (from: number, to: number) => ({
  from,
  to,
  kind: 'reads',
  provenance: 'resolved',
  candidates: 0,
  certain: true,
});

// hono: `opt?.fetch` on `opt?: ClientRequestOptions`, `ClientRequestOptions<T> = { fetch?: … }
// & (…)`. scip-typescript makes a member of a type literal a local of its own file, so the
// reading file names it with a local of its own that it never defines. Only a receiver
// declared as the type, and the member being one of that type's own literal, tie the two.
it('credits a type literal member SCIP keeps local only when read on a receiver of its type', () => {
  const source = new Map([
    [
      'types.ts',
      'export type Opts<T> = {\n  fetch?: F\n  init?: I\n  nested: { /* } */\n    fetch: string\n  }\n} & X\n' +
        'call({\n  fetch: g,\n})\nconst later = {\n  init: h,\n}\n',
    ],
    ['other.ts', 'export type OtherOpts = {\n  fetch?: F\n}\n'],
    [
      'use.ts',
      'function go(opt: Opts) {\n  opt.fetch\n}\n' +
        'function own(init: I) {\n  init\n}\n' +
        'function named(opt: Opts) {\n  opt.fetch\n}\n' +
        'function bare(opt) {\n  opt.fetch\n}\n' +
        'function two(opt: Opts) {\n  opt.init\n}\n',
    ],
  ]);
  const idx: ScipIndex = {
    documents: [
      doc('types.ts', [
        occ(0, 12, 'ts p `types.ts`/Opts#', 1, 16),
        occ(0, 17, 'ts p `types.ts`/Opts#[T]', 1, 18), // declared after the type's name
        occ(1, 2, 'local 2', 1, 7),
        occ(2, 2, 'local 3', 1, 6),
        occ(3, 2, 'local 4', 1, 8),
        occ(4, 4, 'local 5', 1, 9), // `nested.fetch`: a member of a literal inside Opts
        occ(8, 2, 'local 6', 1, 7), // `fetch` of a literal after Opts, with no declaration between
        occ(10, 6, 'ts p `types.ts`/later.', 1, 11),
        occ(11, 2, 'local 7', 1, 6), // `init` of `later`
      ]),
      doc('other.ts', [
        occ(0, 12, 'ts p `other.ts`/OtherOpts#', 1, 21),
        occ(1, 2, 'local 1', 1, 7),
      ]),
      doc('use.ts', [
        occ(0, 9, 'ts p `use.ts`/go().', 1, 11),
        occ(0, 12, 'local 5', 1, 15), // the parameter `opt`
        occ(0, 17, 'ts p `types.ts`/Opts#', 0, 21),
        occ(1, 2, 'local 5', 0, 5),
        occ(1, 6, 'local 7', 0, 11), // `fetch`: defined nowhere in use.ts
        occ(3, 9, 'ts p `use.ts`/own().', 1, 12),
        occ(3, 13, 'local 8', 1, 17), // the parameter `init`
        occ(4, 2, 'local 8', 0, 6),
        occ(6, 9, 'ts p `use.ts`/named().', 1, 14),
        occ(6, 15, 'local 9', 1, 18),
        occ(6, 20, 'ts p `types.ts`/Opts#', 0, 24),
        occ(7, 2, 'local 9', 0, 5),
        occ(7, 6, 'ts p `types.ts`/Opts#fetch.', 0, 11),
        occ(9, 9, 'ts p `use.ts`/bare().', 1, 13),
        occ(9, 14, 'local 10', 1, 17), // `opt`, of no type SCIP names
        occ(10, 2, 'local 10', 0, 5),
        occ(10, 6, 'local 11', 0, 11),
        occ(12, 9, 'ts p `use.ts`/two().', 1, 12),
        occ(12, 13, 'local 12', 1, 16),
        occ(12, 18, 'ts p `types.ts`/Opts#', 0, 22),
        occ(13, 2, 'local 12', 0, 5),
        occ(13, 6, 'local 13', 0, 10),
      ]),
    ],
  };
  const g = {
    nodes: new Map(
      [
        node(0, 'field', 'Opts.fetch', 'types.ts', 2),
        node(1, 'field', 'Opts.init', 'types.ts', 3),
        node(2, 'function', 'go', 'use.ts', 1, 3),
        node(3, 'function', 'own', 'use.ts', 4, 6),
        node(4, 'function', 'named', 'use.ts', 7, 9),
        node(5, 'field', 'OtherOpts.fetch', 'other.ts', 2),
        node(6, 'function', 'bare', 'use.ts', 10, 12),
        node(7, 'field', 'Opts.nested.fetch', 'types.ts', 5),
        node(8, 'field', 'fetch', 'types.ts', 9),
        node(9, 'field', 'later.init', 'types.ts', 12),
        node(10, 'function', 'two', 'use.ts', 13, 15),
      ].map((n) => [n.id, n]),
    ),
    edges: [
      reads(2, 0),
      reads(2, 5),
      reads(2, 7),
      reads(2, 8),
      reads(3, 1),
      reads(4, 0),
      reads(6, 0),
      reads(10, 1),
      reads(10, 9),
    ],
  };
  const { scores, wrong } = scoreEdges(g, new ScipText(idx, 'utf-16', source));
  expect(scores.certain.adjustments.local_member).toBe(2);
  expect(wrong.map((w) => w.example)).toEqual([
    expect.stringContaining('go -> OtherOpts.fetch'),
    expect.stringContaining('go -> Opts.nested.fetch'),
    expect.stringContaining('go -> fetch types.ts:9'),
    expect.stringContaining('own -> Opts.init'),
    expect.stringContaining('named -> Opts.fetch'),
    expect.stringContaining('bare -> Opts.fetch'),
    expect.stringContaining('two -> later.init'),
  ]);
});

it('places a member by tokens, comments and strings aside, in the one literal its type opens', () => {
  expect(tokens('a /* } */ \'b}\' "c" // }\n`d` => {')).toEqual(['a', '=>', '{']);
  expect(tokens(`a \`\${b}\``)).toBeUndefined();
  expect(tokens("a 'b")).toBeUndefined();
  expect(tokens('a /* b')).toBeUndefined();
  const type = (text: string) => directMember('type', text);
  expect(type('Opts = {\n  ')).toBe(true);
  expect(type('Opts<T = Map<K, V>> = {\n  a: 1 // }\n  ')).toBe(true);
  expect(type('Opts = { a: { /* } */\n    ')).toBe(false);
  expect(type("Opts = { a: '{'\n  b: {\n  }\n  ")).toBe(true);
  expect(type('Opts = Other;\nconsume({ ')).toBe(false);
  expect(type('Opts = { a: 1 } & { ')).toBe(false);
  expect(type('Opts = Wrap<{ ')).toBe(false);
  expect(type('Opts = { a: 1 }\nconsume({ ')).toBe(false);
  // A line comment ends at every line terminator, U+2028 and U+2029 included.
  expect(type('T = { // note\u2028 nested: {\n fetch')).toBe(false);
  expect(type('T = { // note\u2029 nested: {\n fetch')).toBe(false);
  const iface = (text: string) => directMember('interface', text);
  expect(iface('Opts extends A, B.C<{ x: 1 }> {\n  ')).toBe(true);
  expect(iface('Opts { a: { ')).toBe(false);
  expect(iface('Opts = { ')).toBe(false);
});

it('finds the declaring keyword across comments and lines', () => {
  expect(declarationKind('export type ')).toBe('type');
  expect(declarationKind('export type /* note */ ')).toBe('type');
  expect(declarationKind('export declare interface // note\n  ')).toBe('interface');
  expect(declarationKind('type /* a\n b */\n')).toBe('type');
  expect(declarationKind('const x = ')).toBeUndefined();
  expect(declarationKind('// type ')).toBeUndefined();
  expect(declarationKind('mytype ')).toBeUndefined();
  // A `//` in a string is the string's: the keyword after it stands.
  expect(declarationKind('const url = "https://example"; export type ')).toBe('type');
  expect(declarationKind("const u = 'a/*'; interface ")).toBe('interface');
  expect(declarationKind('a.type ')).toBeUndefined();
});

// `status: 1` in a literal is `status0:` to scip-typescript, or a local nobody declares: whose
// member it fills is not said. An assignment and a read are, and are held to it.
it('does not judge what an object literal writes by its keys, and judges an assignment', () => {
  const source = new Map([
    ['types.ts', 'export interface Row {\n  status: number\n}\n'],
    [
      'use.ts',
      'function make(): Row {\n  return { status: 1 }\n}\n' +
        'function brief(status) {\n  save({ status })\n}\n' +
        'function set(row) {\n  row.status = 2\n}\n' +
        'function both(row) {\n  save({ status: 1 })\n  row.status = 2\n}\n' +
        'function more(row) {\n  save({ status: 1 })\n  row.status ??= 2\n}\n',
    ],
  ]);
  const other = 'ts p `types.ts`/Other#status.';
  const idx: ScipIndex = {
    documents: [
      doc('types.ts', [occ(1, 2, 'ts p `types.ts`/Row#status.', 1, 8)]),
      doc('use.ts', [
        occ(1, 11, 'ts p `use.ts`/status0:', 1, 17),
        occ(4, 9, 'local 3', 0, 15),
        occ(4, 9, 'ts p `use.ts`/brief().(status)', 0, 15),
        occ(7, 6, other, 0, 12),
        occ(10, 9, 'ts p `use.ts`/status1:', 1, 15),
        occ(11, 6, other, 0, 12),
        occ(14, 9, 'ts p `use.ts`/status2:', 1, 15),
        occ(15, 6, other, 0, 12),
      ]),
    ],
  };
  const writes = (from: number) => ({ ...reads(from, 0), kind: 'writes' });
  const nodes = [
    node(0, 'field', 'Row.status', 'types.ts', 2),
    node(1, 'function', 'make', 'use.ts', 1, 3),
    node(2, 'function', 'brief', 'use.ts', 4, 6),
    node(3, 'function', 'set', 'use.ts', 7, 9),
    node(4, 'function', 'both', 'use.ts', 10, 13),
    node(5, 'function', 'more', 'use.ts', 14, 17),
  ];
  const { scores, wrong } = scoreEdges(
    {
      nodes: new Map(nodes.map((n) => [n.id, n])),
      edges: [writes(1), writes(2), writes(3), writes(4), writes(5), reads(1, 0)],
    },
    new ScipText(idx, 'utf-16', source),
  );
  expect(scores.certain.literalKeys).toBe(2);
  expect(scores.certain.raw.judged).toBe(4);
  expect(wrong.map((w) => w.example)).toEqual([
    expect.stringContaining('set -> Row.status'),
    expect.stringContaining('both -> Row.status'),
    expect.stringContaining('more -> Row.status'),
    expect.stringContaining('make -> Row.status'),
  ]);
});
