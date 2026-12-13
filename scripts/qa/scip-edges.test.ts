import { describe, expect, it } from 'bun:test';

import type { ScipIndex } from './scip-decode.ts';
import {
  type GraphEdge,
  parseGraph,
  ranked,
  ScipText,
  scoreEdges,
  shortName,
} from './scip-edges.ts';

const ts = new Map([
  ['a.ts', 'export class C {\n  constructor() {}\n}\nexport function f() {}\n'],
  ['b.ts', 'export function use(f) {\n  new C()\n  f()\n  g()\n}\nexport function h() { f() }\n'],
]);
const occ = (line: number, character: number, symbol: string, roles = 0) => ({
  line,
  character,
  symbol,
  roles,
});
const doc = (path: string, occurrences: ReturnType<typeof occ>[]) => ({
  path,
  encoding: 'utf-16' as const,
  occurrences,
});
const index: ScipIndex = {
  documents: [
    doc('a.ts', [
      occ(0, 13, 'ts p `a.ts`/C#', 1),
      occ(1, 2, 'ts p `a.ts`/C#`<constructor>`().', 1),
      occ(3, 16, 'ts p `a.ts`/f().', 1),
    ]),
    doc('b.ts', [
      occ(0, 16, 'ts p `b.ts`/use().', 1),
      occ(0, 20, 'local 1', 1),
      occ(1, 6, 'ts p `a.ts`/C#`<constructor>`().'),
      occ(2, 2, 'local 1'),
      occ(5, 16, 'ts p `b.ts`/h().', 1),
      occ(5, 22, 'ts p `a.ts`/f().'),
    ]),
  ],
};
const node = (id: number, kind: string, name: string, path: string, line: number, end = line) => ({
  id,
  kind,
  name,
  path,
  line,
  end_line: end,
});
const nodes = [
  node(0, 'class', 'C', 'a.ts', 1, 3),
  node(1, 'function', 'f', 'a.ts', 4),
  node(2, 'function', 'use', 'b.ts', 1, 5),
  node(3, 'function', 'h', 'b.ts', 6),
  node(4, 'function', 'ghost', 'a.ts', 2),
];
const edge = (from: number, to: number, kind = 'calls', certain = true): GraphEdge => ({
  from,
  to,
  kind,
  provenance: certain ? 'resolved' : 'heuristic',
  certain,
});
const graph = (edges: GraphEdge[]) => ({ nodes: new Map(nodes.map((n) => [n.id, n])), edges });
const score = (edges: GraphEdge[]) => scoreEdges(graph(edges), new ScipText(index, 'utf-16', ts));

describe('scoreEdges', () => {
  it('confirms an edge whose source references the target, and no other', () => {
    const { scores, wrong } = score([edge(3, 1), edge(2, 1)]);
    expect(scores.certain.raw).toEqual({ judged: 2, right: 1, precision: 0.5 });
    expect(scores.certain.adjusted).toEqual(scores.certain.raw);
    expect(wrong).toHaveLength(1);
    expect(wrong[0]?.cause).toContain('a local or parameter'); // use()'s own `f`
    expect(wrong[0]?.example).toContain('b.ts:3 use -> f a.ts:4, SCIP b.ts:1');
  });

  it('moves a constructor call in adjusted only, and counts the rule', () => {
    const { scores } = score([edge(2, 0, 'instantiates')]);
    expect(scores.certain.raw.right).toBe(0);
    expect(scores.certain.adjusted.right).toBe(1);
    expect(scores.certain.adjustments).toEqual({ constructor: 1, module_function: 0 });
  });

  it('keeps a silent edge wrong in both numbers: no rule excuses it', () => {
    const { scores } = score([edge(3, 0)]);
    expect(scores.certain.silent).toBe(1);
    expect(scores.certain.adjusted).toEqual({ judged: 1, right: 0, precision: 0 });
  });

  it('lists a silent edge SCIP gave no answer for, and still counts it wrong', () => {
    const source = new Map([
      ['env.rb', 'def get_header\nend\ndef other\nend\n'],
      ['use.rb', 'def body\n  get_header(INPUT)\nend\ndef none\n  x(INPUT) # no_get_header\nend\n'],
    ]);
    const idx: ScipIndex = {
      documents: [
        doc('env.rb', [occ(0, 4, 'rb p Env#get_header().', 1), occ(2, 4, 'rb p Env#other().', 1)]),
        doc('use.rb', [occ(1, 13, 'rb p INPUT.'), occ(4, 4, 'rb p INPUT.')]),
      ],
    };
    const g = {
      nodes: new Map(
        [
          node(0, 'method', 'Env::get_header', 'env.rb', 1),
          node(1, 'method', 'body', 'use.rb', 1, 3),
          node(2, 'method', 'none', 'use.rb', 4, 6),
        ].map((n) => [n.id, n]),
      ),
      edges: [edge(1, 0), edge(2, 0)],
    };
    const { scores, noAnswer } = scoreEdges(g, new ScipText(idx, 'utf-8', source));
    expect(noAnswer).toEqual([{ cause: 'Env::get_header env.rb:1', example: 'use.rb:2' }]);
    expect(scores.certain).toMatchObject({ silent: 2, noAnswer: 1 });
    expect(scores.certain.adjusted).toEqual({ judged: 2, right: 0, precision: 0 });
  });

  it('scores candidates apart, skips structure, and counts targets SCIP does not define', () => {
    const { scores } = score([
      edge(3, 1, 'calls_candidate', false),
      edge(2, 1, 'contains'),
      edge(3, 4),
    ]);
    expect(scores.candidate).toEqual({ judged: 1, right: 1, precision: 1 });
    expect(scores.certain.raw.judged).toBe(0);
    expect(scores.certain.unjudged).toBe(1);
  });

  it('accepts module_function for the module that declares it, not a method of the same name', () => {
    const source = new Map([
      ['m.rb', 'def mime\nend\nmodule_function :mime\ndef self.prio\nend\ndef prio\nend\n'],
      ['u.rb', 'def a\n  Mime.mime; Mime.prio\nend\n'],
    ]);
    const idx: ScipIndex = {
      documents: [
        doc('m.rb', [
          occ(0, 4, 'rb p Mime#mime().', 1),
          occ(2, 17, 'rb p `<Class:Mime>`#mime().', 1),
          occ(3, 9, 'rb p `<Class:Mime>`#prio().', 1),
          occ(5, 4, 'rb p Mime#prio().', 1),
        ]),
        doc('u.rb', [
          occ(1, 7, 'rb p `<Class:Mime>`#mime().'),
          occ(1, 18, 'rb p `<Class:Mime>`#prio().'),
        ]),
      ],
    };
    const g = {
      nodes: new Map(
        [
          node(0, 'method', 'Mime::mime', 'm.rb', 1),
          node(1, 'method', 'Mime::prio', 'm.rb', 6),
          node(2, 'method', 'a', 'u.rb', 1, 3),
        ].map((n) => [n.id, n]),
      ),
      edges: [edge(2, 0), edge(2, 1)],
    };
    const { scores, wrong } = scoreEdges(g, new ScipText(idx, 'utf-8', source));
    expect(scores.certain.adjustments.module_function).toBe(1);
    expect(wrong).toHaveLength(1); // the instance method for the module's own: ours to fix
  });
});

it('reads nodes and edges from the JSONL export and ranks causes by count', () => {
  const g = parseGraph(
    `${JSON.stringify({ type: 'node', ...nodes[0] })}\n${JSON.stringify({ type: 'edge', ...edge(0, 1) })}\n`,
  );
  expect(g.nodes.get(0)?.name).toBe('C');
  expect(g.edges).toHaveLength(1);
  const rows = ['x', 'y', 'y'].map((cause, i) => ({ cause, example: `e${i}` }));
  expect(ranked(rows, 1)).toEqual([
    { cause: 'y', count: 2, examples: ['e1'] },
    { cause: 'x', count: 1, examples: ['e0'] },
  ]);
  expect([shortName('A::b'), shortName('A.b'), shortName('b')]).toEqual(['b', 'b', 'b']);
});
