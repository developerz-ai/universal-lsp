import { expect, it } from 'bun:test';

import { parseGraph, ScipText, shortName } from './scip-text.ts';

const occ = (line: number, symbol: string) => ({ line, character: 0, end: 0, symbol, roles: 0 });
const node = (kind: string, line: number, end: number) => ({
  id: 0,
  kind,
  name: 'f',
  path: 'a.ts',
  line,
  end_line: end,
});

it('finds the occurrences of a span however the index orders them', () => {
  const lines = [7, 2, 4, 2, 0, 5, 3];
  const idx = {
    documents: [
      {
        path: 'a.ts',
        encoding: 'utf-16' as const,
        occurrences: lines.map((l, i) => occ(l, `s${i}`)),
      },
    ],
  };
  const scip = new ScipText(idx, 'utf-16', new Map([['a.ts', '\n'.repeat(8)]]));
  const at = (from: number, to: number) =>
    scip.inside(node('function', from, to)).map((o) => o.line);
  expect(at(3, 5)).toEqual([2, 2, 3, 4]);
  expect(at(1, 1)).toEqual([0]);
  expect(at(2, 2)).toEqual([]);
  expect(at(8, 99)).toEqual([7]);
  expect(scip.inside(node('file', 0, 0))).toHaveLength(lines.length);
});

it('splits each source once, however often its lines are read', () => {
  const scip = new ScipText({ documents: [] }, 'utf-16', new Map([['a.ts', 'x\ny\n']]));
  expect(scip.lines('a.ts')).toBe(scip.lines('a.ts'));
});

it('reads nodes and edges from the JSONL export', () => {
  const g = parseGraph(
    `${JSON.stringify({ type: 'node', ...node('class', 1, 3), name: 'C' })}\n` +
      `${JSON.stringify({ type: 'edge', from: 0, to: 1, kind: 'calls', provenance: 'resolved', candidates: 0, certain: true })}\n`,
  );
  expect(g.nodes.get(0)?.name).toBe('C');
  expect(g.edges).toHaveLength(1);
  expect([shortName('A::b'), shortName('A.b'), shortName('b')]).toEqual(['b', 'b', 'b']);
});

it('tells a title from a name, by the quote it stands in', () => {
  const text = 'it("adds", () => {});\nfunction adds() {}\nit(`a b`);\n';
  const idx = { documents: [{ path: 'a:b.ts', encoding: 'utf-16' as const, occurrences: [] }] };
  const scip = new ScipText(idx, 'utf-16', new Map([['a:b.ts', text]]));
  const titles = ['a:b.ts:0:3', 'a:b.ts:0:4', 'a:b.ts:1:9', 'a:b.ts:2:4', 'a:b.ts:9:0', 'odd'];
  expect(titles.filter((place) => scip.isTitle(place))).toEqual([
    'a:b.ts:0:3',
    'a:b.ts:0:4',
    'a:b.ts:2:4',
  ]);
});
