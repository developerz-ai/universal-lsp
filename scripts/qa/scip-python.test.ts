import { expect, it } from 'bun:test';

import type { ScipIndex } from './scip-decode.ts';
import { scoreEdges } from './scip-edges.ts';
import { ScipText } from './scip-text.ts';

const P = 'scip-python python shop 1 `shop`/';
const TEXT = [
  'class Base:', //                        1
  '    side: int', //                      2
  'class Box(Base):', //                   3
  '    def __init__(self, side, top):', // 4
  '        self.side: int = side', //      5
  '        self.top = top', //             6
  '    def grow(self):', //                7
  '        self.depth = 1', //             8
  '    def area(self):', //                9
  '        return self.side', //          10
  'class Other:', //                      11
  '    def __init__(self):', //           12
  '        self.side = 2', //             13
  '',
].join('\n');

const def = (line: number, character: number, name: string, length: number) => ({
  line: line - 1,
  character,
  end: character + length,
  symbol: P + name,
  roles: 1,
});
const read = (line: number, character: number, name: string, length: number) => ({
  ...def(line, character, name, length),
  roles: 8,
});
/** As scip-python 0.6.8 has it: a definition where an attribute is first assigned, and the
 * parameter that is assigned, but no write. */
const idx: ScipIndex = {
  documents: [
    {
      path: 'shop.py',
      encoding: 'utf-16',
      occurrences: [
        def(1, 6, 'Base#', 4),
        def(2, 4, 'Base#side.', 4),
        def(3, 6, 'Box#', 3),
        read(3, 10, 'Base#', 4),
        def(4, 8, 'Box#__init__().', 8),
        def(4, 23, 'Box#__init__().(side)', 4),
        def(4, 29, 'Box#__init__().(top)', 3),
        def(5, 13, 'Box#side.', 4),
        read(5, 25, 'Box#__init__().(side)', 4),
        def(6, 13, 'Box#top.', 3),
        read(6, 19, 'Box#__init__().(top)', 3),
        def(7, 8, 'Box#grow().', 4),
        def(8, 13, 'Box#depth.', 5),
        def(9, 8, 'Box#area().', 4),
        read(10, 20, 'Box#side.', 4),
        def(11, 6, 'Other#', 5),
        def(12, 8, 'Other#__init__().', 8),
        def(13, 13, 'Other#side.', 4),
      ],
    },
  ],
};

const nodes = {
  base: { kind: 'field', name: 'Base.side', line: 2, end_line: 2 },
  box: { kind: 'class', name: 'Box', line: 3, end_line: 10 },
  init: { kind: 'method', name: 'Box.__init__', line: 4, end_line: 6 },
  side: { kind: 'field', name: 'Box.side', line: 5, end_line: 5 },
  top: { kind: 'field', name: 'Box.top', line: 6, end_line: 6 },
  grow: { kind: 'method', name: 'Box.grow', line: 7, end_line: 8 },
  depth: { kind: 'field', name: 'Box.depth', line: 8, end_line: 8 },
  area: { kind: 'method', name: 'Box.area', line: 9, end_line: 10 },
  other: { kind: 'field', name: 'Other.side', line: 13, end_line: 13 },
};
type Name = keyof typeof nodes;

function judge(from: Name, kind: string, to: Name) {
  const names = Object.keys(nodes) as Name[];
  const graph = {
    nodes: new Map(names.map((n, id) => [id, { id, path: 'shop.py', ...nodes[n] }])),
    edges: [
      {
        from: names.indexOf(from),
        to: names.indexOf(to),
        kind,
        provenance: 'resolved',
        candidates: 0,
        certain: true,
      },
    ],
  };
  const scip = new ScipText(idx, 'utf-16', new Map([['shop.py', TEXT]]));
  const { raw, adjusted, adjustments } = scoreEdges(graph, scip).scores.certain;
  return { raw: raw.right, adjusted: adjusted.right, rule: adjustments.own_attribute };
}

const credited = { raw: 0, adjusted: 1, rule: 1 };
const wrong = { raw: 0, adjusted: 0, rule: 0 };

it('credits the write of an attribute where SCIP defines that very attribute', () => {
  expect(judge('init', 'writes', 'side')).toEqual(credited); // with a type
  expect(judge('init', 'writes', 'top')).toEqual(credited);
  expect(judge('grow', 'writes', 'depth')).toEqual(credited); // not in `__init__` alone
});

it('still counts wrong a write to another attribute of the name', () => {
  expect(judge('init', 'writes', 'base')).toEqual(wrong);
  expect(judge('init', 'writes', 'other')).toEqual(wrong);
});

it('still counts wrong a write of what another method defines', () => {
  expect(judge('init', 'writes', 'depth')).toEqual(wrong);
  expect(judge('area', 'writes', 'side')).toEqual({ raw: 1, adjusted: 1, rule: 0 }); // SCIP names it there
  expect(judge('grow', 'writes', 'side')).toEqual(wrong);
});

it('still counts wrong a read, and a write drawn from the class', () => {
  expect(judge('init', 'reads', 'top')).toEqual(wrong);
  expect(judge('box', 'writes', 'top')).toEqual(wrong);
});
