import { describe, expect, it } from 'bun:test';

import type { ScipIndex } from './scip-decode.ts';
import { scoreEdges } from './scip-edges.ts';
import { type GraphEdge, ScipText } from './scip-text.ts';

/** `end` as decoded; by default the empty range, which spells nothing beyond the source. */
const occ = (line: number, character: number, symbol: string, roles = 0, end = character) => ({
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
const edge = (from: number, to: number, kind = 'calls', certain = true): GraphEdge => ({
  from,
  to,
  kind,
  provenance: certain ? 'resolved' : 'heuristic',
  candidates: 0,
  certain,
});

describe('an `overrides` edge', () => {
  it('is right where SCIP says that its method implements the other', () => {
    const lines = ['class A { m() }', 'class B { m() }', 'class C { m() }', 'class D { m() }'];
    const m = (name: string) => `ts p \`m.ts\`/${name}#m().`;
    const methods: ScipIndex = {
      documents: [
        doc(
          'm.ts',
          ['A', 'B', 'C', 'D'].map((c, i) => occ(i, 10, m(c), 1)),
        ),
      ],
      implementations: new Map([
        [m('B'), [m('A')]],
        [m('C'), [m('B')]],
      ]),
    };
    const all = ['A', 'B', 'C', 'D'].map((c, i) => node(i, 'method', `${c}.m`, 'm.ts', i + 1));
    const judge = (from: number, to: number) => {
      const { certain } = scoreEdges(
        { nodes: new Map(all.map((n) => [n.id, n])), edges: [edge(from, to, 'overrides')] },
        new ScipText(methods, 'utf-16', new Map([['m.ts', lines.join('\n')]])),
      ).scores;
      return [certain.raw.right, certain.raw.judged, certain.unjudged];
    };
    expect(judge(1, 0)).toEqual([1, 1, 0]);
    expect(judge(2, 0)).toEqual([1, 1, 0]); // through B
    expect(judge(2, 3)).toEqual([0, 1, 0]); // it overrides another
    expect(judge(3, 0)).toEqual([0, 0, 1]); // of D, SCIP says nothing
  });

  it('is wrong where scip-clang knows of no such relation, but in a template', () => {
    const text = [
      'struct A { virtual void m(); };',
      'struct B : Z { void m(); };',
      'template <class T>',
      'struct C : A { void m(); };',
      'template <> struct D<int> { void m(); };',
    ];
    const names = [
      ['A', 0],
      ['B', 1],
      ['C', 3],
      ['D', 4],
    ] as const;
    const at = (line: number) => (text[line] as string).lastIndexOf('m(');
    const clang: ScipIndex = {
      documents: [
        doc(
          'm.h',
          names.map(([c, l]) => occ(l, at(l), `cxx . . $ ${c}#m(1a).`, 1)),
        ),
      ],
    };
    const all = names.flatMap(([c, l], i) => [
      node(2 * i, 'method', `${c}::m`, 'm.h', l + 1),
      node(2 * i + 1, 'struct', c, 'm.h', l + 1),
    ]);
    const judge = (from: number) => {
      const { scores, wrong } = scoreEdges(
        { nodes: new Map(all.map((n) => [n.id, n])), edges: [edge(from, 0, 'overrides')] },
        new ScipText(clang, 'utf-16', new Map([['m.h', text.join('\n')]])),
      );
      return [wrong.length, scores.certain.adjusted.judged, scores.certain.unjudged];
    };
    expect(judge(2)).toEqual([1, 1, 0]); // B's m overrides nothing of A
    expect(judge(4)).toEqual([0, 0, 1]); // in a template, SCIP does not say
    expect(judge(6)).toEqual([1, 1, 0]); // a full specialisation is a plain class
  });
});
