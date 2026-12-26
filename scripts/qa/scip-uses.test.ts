import { describe, expect, it } from 'bun:test';

import { type Graph, type GraphEdge, type GraphNode, ScipText } from './scip-text.ts';
import { scoreUses, useRows } from './scip-uses.ts';

const source = new Map([
  ['a.ts', 'export interface Deps {\n  load(): void;\n}\nexport function boot() {}\n'],
  [
    'b.ts',
    "import { boot } from './a';\nexport function one(d) {\n  boot();\n  d.load();\n}\n" +
      'export function two(d) {\n  d.load();\n  d.load();\n}\n',
  ],
]);
const at = (line: number, character: number, symbol: string, roles = 0) => ({
  line,
  character,
  end: character,
  symbol,
  roles,
});
const LOAD = 'ts p `a.ts`/Deps#load().';
const BOOT = 'ts p `a.ts`/boot().';
const scip = new ScipText(
  {
    documents: [
      {
        path: 'a.ts',
        encoding: 'utf-16' as const,
        occurrences: [at(1, 2, LOAD, 1), at(3, 16, BOOT, 1)],
      },
      {
        path: 'b.ts',
        encoding: 'utf-16' as const,
        occurrences: [
          at(0, 9, BOOT),
          at(2, 2, BOOT),
          at(3, 4, LOAD),
          at(6, 4, LOAD),
          at(7, 4, LOAD),
          at(7, 6, 'ts lib `x.ts`/gone().'),
        ],
      },
    ],
  },
  'utf-16',
  source,
);
const node = (id: number, kind: string, name: string, path: string, line = 0, end_line = line) =>
  [id, { id, kind, name, path, line, end_line }] as [number, GraphNode];
const edge = (from: number, to: number, certain = true): GraphEdge => ({
  from,
  to,
  kind: 'calls',
  provenance: certain ? 'resolved' : 'heuristic',
  candidates: certain ? 0 : 2,
  certain,
});
const graph = (edges: GraphEdge[]): Graph => ({
  nodes: new Map([
    node(0, 'method', 'Deps.load', 'a.ts', 2),
    node(1, 'function', 'boot', 'a.ts', 4),
    node(2, 'function', 'one', 'b.ts', 2, 5),
    node(3, 'function', 'two', 'b.ts', 6, 9),
    node(4, 'file', 'b.ts', 'b.ts'),
  ]),
  edges,
});

describe('uses that SCIP has', () => {
  it('are proven by a certain edge from the definition around them', () => {
    const scores = scoreUses(graph([edge(2, 0), edge(3, 0, false), edge(4, 1)]), scip);
    expect(scores).toEqual([
      { kind: 'method', uses: 3, certain: 1, candidate: 2 },
      // The import is the file's; what `one` calls is not proven by it.
      { kind: 'function', uses: 2, certain: 1, candidate: 0 },
    ]);
    expect(useRows(scores)).toEqual([
      ['method', 3, '33.3%', '66.7%', '0.0%'],
      ['function', 2, '50.0%', '0.0%', '50.0%'],
      ['all', 5, '40.0%', '40.0%', '20.0%'],
    ]);
  });

  it('count where no edge is at all', () => {
    expect(useRows(scoreUses(graph([]), scip)).at(-1)).toEqual([
      'all',
      5,
      '0.0%',
      '0.0%',
      '100.0%',
    ]);
  });
});
