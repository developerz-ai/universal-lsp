import { describe, expect, it } from 'bun:test';

import type { ScipIndex } from './scip-decode.ts';
import { ranked, scoreEdges } from './scip-edges.ts';
import { type GraphEdge, ScipText } from './scip-text.ts';

const ts = new Map([
  ['a.ts', 'export class C {\n  constructor() {}\n}\nexport function f() {}\n'],
  ['b.ts', 'export function use(f) {\n  new C()\n  f()\n  g()\n}\nexport function h() { f() }\n'],
]);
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
    expect(scores.certain.adjustments).toMatchObject({ constructor: 1, module_function: 0 });
  });

  // ripgrep's 106 `impl Flag for X {}`: the line is outside the struct's own lines.
  it('accepts an implemented trait in adjusted, by the line that names both', () => {
    const lines = [
      'trait Flag {}',
      'struct One;',
      'impl Flag for One {}',
      'struct Two;',
      'impl<T: Flag> Other<T> for Two {}',
      'struct Three;',
      'fn both(f: Flag, t: Three) {}',
      'struct Four<T>(T);',
      'impl<T> Flag<T> for Four<T> {}',
      'struct Five;',
      'impl Flag for Four<Five> {}',
      'impl Flag for &Five {}',
      'struct Six;',
      'impl<T: Flag<u8>> Other<T> for Six {}',
      'struct Seven;',
      'impl Flag<Box<dyn Fn(u8) -> Vec<u8>>> for Seven {}',
      'struct Eight<T>(T);',
      'impl<T: Flag<{ 1 << 2 }>> Other<{ 2 > 1 }> for Eight<T> {}',
    ];
    const sym = (name: string) => `rust-analyzer cargo p 1 ${name}#`;
    const names = ['Flag', 'One', 'Two', 'Three', 'Four', 'Five', 'Six', 'Seven', 'Eight'];
    const occurrences = lines.flatMap((text, line) =>
      names.flatMap((name) => {
        const at = text.search(new RegExp(`\\b${name}\\b`));
        const def = new RegExp(`^(trait|struct) ${name}\\b`).test(text);
        return at < 0 ? [] : [occ(line, at, sym(name), def ? 1 : 0, at + name.length)];
      }),
    );
    const scip = new ScipText(
      { documents: [doc('a.rs', occurrences)] },
      'utf-16',
      new Map([['a.rs', lines.join('\n')]]),
    );
    const at = [1, 2, 4, 6, 8, 10, 13, 15, 17];
    const types = names.map((name, id) => node(id, 'class', name, 'a.rs', at[id] as number));
    const judge = (from: number, kind = 'extends') =>
      scoreEdges(
        { nodes: new Map(types.map((n) => [n.id, n])), edges: [edge(from, 0, kind)] },
        scip,
      ).scores.certain;
    for (const implementor of [1, 4, 7]) {
      expect(judge(implementor).raw.right).toBe(0);
      expect(judge(implementor).adjusted.right).toBe(1);
      expect(judge(implementor).adjustments.impl).toBe(1);
    }
    expect(judge(2).adjusted.right).toBe(0); // a bound of another trait's impl
    expect(judge(6).adjusted.right).toBe(0); // a bound that takes arguments of its own
    expect(judge(8).adjusted.right).toBe(0); // the same, with operators that look like brackets
    expect(judge(3).adjusted.right).toBe(0); // both on a line that implements nothing
    expect(judge(5).adjusted.right).toBe(0); // an argument of the type that implements it
    expect(judge(1, 'calls').adjusted.right).toBe(0);
  });

  it('keeps a silent edge wrong in both numbers: no rule excuses it', () => {
    const { scores } = score([edge(3, 0)]);
    expect(scores.certain.silent).toBe(1);
    expect(scores.certain.adjusted).toEqual({ judged: 1, right: 0, precision: 0 });
  });

  // rack: `def call(env) @head.call env` read as "another function", the def of `call`
  // itself; `return if @closed; @closed = true` as "another term", its own write.
  it('calls an edge silent when the name SCIP has there is the source itself or a write of the target', () => {
    const source = new Map([
      ['h.rb', 'def call\nend\n'],
      [
        'd.rb',
        'def call\n  @head.call\nend\ndef close\n  return if @closed\n  @closed = true\nend\n',
      ],
    ]);
    const idx: ScipIndex = {
      documents: [
        doc('h.rb', [occ(0, 4, 'rb p H#call().', 1, 8)]),
        doc('d.rb', [
          occ(0, 4, 'rb p D#call().', 1, 8),
          occ(5, 2, 'rb p D#`@closed`.', 1, 9), // and nothing for the read above it
        ]),
      ],
    };
    const g = {
      nodes: new Map(
        [
          node(0, 'method', 'H::call', 'h.rb', 1),
          node(1, 'method', 'D::call', 'd.rb', 1, 3),
          node(2, 'field', 'D::@closed', 'd.rb', 6),
          node(3, 'method', 'D::close', 'd.rb', 4, 7),
        ].map((n) => [n.id, n]),
      ),
      edges: [edge(1, 0), edge(3, 2, 'reads')],
    };
    const { scores, wrong } = scoreEdges(g, new ScipText(idx, 'utf-8', source));
    expect(wrong.map((w) => w.cause)).toEqual([
      'calls/resolved to a method; SCIP never mentions the name there (silent)',
      'reads/resolved to a field; SCIP never mentions the name there (silent)',
    ]);
    expect(scores.certain.silent).toBe(2);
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

  it('keeps a same-named method of another module in the file wrong', () => {
    const source = new Map([
      ['m.rb', 'module A\n  def f; end\n  module_function :f\nend\nmodule B\n  def f; end\nend\n'],
      ['u.rb', 'def a\n  A.f\nend\n'],
    ]);
    const idx: ScipIndex = {
      documents: [
        doc('m.rb', [
          occ(1, 6, 'rb p A#f().', 1, 7),
          occ(2, 19, 'rb p `<Class:A>`#f().', 1, 20),
          occ(5, 6, 'rb p B#f().', 1, 7),
        ]),
        doc('u.rb', [occ(1, 4, 'rb p `<Class:A>`#f().', 0, 5)]),
      ],
    };
    const g = {
      nodes: new Map(
        [
          node(0, 'method', 'A::f', 'm.rb', 2),
          node(1, 'method', 'B::f', 'm.rb', 6),
          node(2, 'method', 'a', 'u.rb', 1, 3),
        ].map((n) => [n.id, n]),
      ),
      edges: [edge(2, 0), edge(2, 1)],
    };
    const { scores, wrong } = scoreEdges(g, new ScipText(idx, 'utf-8', source));
    expect(scores.certain.adjusted).toEqual({ judged: 2, right: 1, precision: 0.5 });
    expect(wrong.map((w) => w.example).join()).toContain('-> B::f m.rb:6');
  });

  it('accepts an instance variable a subclass reads under its own name, not an unrelated class', () => {
    const source = new Map([
      ['base.rb', 'class Base\n  def initialize(app)\n    @app = app\n  end\nend\n'],
      [
        'sub.rb',
        'class Sub < Base\n  def call; @app.call; end\nend\n' +
          'class Leaf < Sub\n  def call; @app.call; end\nend\n' +
          'class Other\n  def call; @app.call; end\nend\n',
      ],
    ]);
    const idx: ScipIndex = {
      documents: [
        doc('base.rb', [occ(0, 6, 'rb p Base#', 1, 10), occ(2, 4, 'rb p Base#`@app`.', 1, 8)]),
        doc('sub.rb', [
          occ(0, 6, 'rb p Sub#', 1, 9),
          occ(0, 12, 'rb p Base#', 0, 16),
          occ(1, 12, 'rb p Sub#`@app`.', 0, 16),
          occ(3, 6, 'rb p Leaf#', 1, 10),
          occ(3, 13, 'rb p Sub#', 0, 16),
          occ(4, 12, 'rb p Leaf#`@app`.', 0, 16),
          occ(6, 6, 'rb p Other#', 1, 11),
          occ(7, 12, 'rb p Other#`@app`.', 0, 16),
        ]),
      ],
    };
    const g = {
      nodes: new Map(
        [
          node(0, 'field', 'Base::@app', 'base.rb', 3),
          node(1, 'method', 'Sub::call', 'sub.rb', 2),
          node(2, 'method', 'Leaf::call', 'sub.rb', 5),
          node(3, 'method', 'Other::call', 'sub.rb', 8),
        ].map((n) => [n.id, n]),
      ),
      edges: [edge(1, 0, 'reads'), edge(2, 0, 'reads'), edge(3, 0, 'reads')],
    };
    const { scores, wrong } = scoreEdges(g, new ScipText(idx, 'utf-8', source));
    expect(scores.certain.adjustments.inherited_ivar).toBe(2);
    expect(scores.certain.raw.right).toBe(0);
    expect(wrong.map((w) => w.example)).toEqual([expect.stringContaining('Other::call')]);
  });

  it('takes the superclass from the inheritance expression alone, not a class later on its line', () => {
    const source = new Map([
      [
        'base.rb',
        'class Base\n  def initialize(app); @app = app; end\nend\n' +
          'class Other\n  def initialize(app); @app = app; end\nend\n',
      ],
      ['sub.rb', 'class Sub < Base; Other.new(1)\n  def call; @app.call; end\nend\n'],
    ]);
    const idx: ScipIndex = {
      documents: [
        doc('base.rb', [
          occ(0, 6, 'rb p Base#', 1, 10),
          occ(1, 23, 'rb p Base#`@app`.', 1, 27),
          occ(3, 6, 'rb p Other#', 1, 11),
          occ(4, 23, 'rb p Other#`@app`.', 1, 27),
        ]),
        doc('sub.rb', [
          occ(0, 6, 'rb p Sub#', 1, 9),
          occ(0, 12, 'rb p Base#', 0, 16),
          occ(0, 18, 'rb p Other#', 0, 23),
          occ(1, 12, 'rb p Sub#`@app`.', 0, 16),
        ]),
      ],
    };
    const g = {
      nodes: new Map(
        [
          node(0, 'field', 'Base::@app', 'base.rb', 2),
          node(1, 'field', 'Other::@app', 'base.rb', 5),
          node(2, 'method', 'Sub::call', 'sub.rb', 2),
        ].map((n) => [n.id, n]),
      ),
      edges: [edge(2, 0, 'reads'), edge(2, 1, 'reads')],
    };
    const { scores, wrong } = scoreEdges(g, new ScipText(idx, 'utf-8', source));
    expect(scores.certain.adjustments.inherited_ivar).toBe(1);
    expect(wrong.map((w) => w.example)).toEqual([expect.stringContaining('-> Other::@app')]);
  });

  // hono: `opt?.fetch` on `opt?: ClientRequestOptions`, `ClientRequestOptions = { fetch?: … }
  // & (…)`. scip-typescript makes a member of a type literal a local of its own file, so the
  // reading file names it with a local of its own that it never defines. Only a receiver
  // declared as the type the member is declared under ties that read to this member.
  it('accepts a type literal member SCIP keeps local to its file, read on a receiver of its type', () => {
    const source = new Map([
      ['types.ts', 'export type Opts<T> = {\n  fetch?: F\n  init?: I\n} & X\n'],
      ['other.ts', 'export type OtherOpts = {\n  fetch?: F\n}\n'],
      [
        'use.ts',
        'function go(opt: Opts) {\n  opt.fetch\n}\n' +
          'function own(init: I) {\n  init\n}\n' +
          'function named(opt: Opts) {\n  opt.fetch\n}\n' +
          'function bare(opt) {\n  opt.fetch\n}\n',
      ],
    ]);
    const idx: ScipIndex = {
      documents: [
        doc('types.ts', [
          occ(0, 12, 'ts p `types.ts`/Opts#', 1, 16),
          occ(0, 17, 'ts p `types.ts`/Opts#[T]', 1, 18), // declared after the type's name
          occ(1, 2, 'local 2', 1, 7),
          occ(2, 2, 'local 3', 1, 6),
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
        ].map((n) => [n.id, n]),
      ),
      edges: [
        edge(2, 0, 'reads'),
        edge(2, 5, 'reads'),
        edge(3, 1, 'reads'),
        edge(4, 0, 'reads'),
        edge(6, 0, 'reads'),
      ],
    };
    const { scores, wrong } = scoreEdges(g, new ScipText(idx, 'utf-16', source));
    expect(scores.certain.adjustments.local_member).toBe(1);
    expect(wrong.map((w) => w.example)).toEqual([
      expect.stringContaining('go -> OtherOpts.fetch'),
      expect.stringContaining('own -> Opts.init'),
      expect.stringContaining('named -> Opts.fetch'),
      expect.stringContaining('bare -> Opts.fetch'),
    ]);
  });

  it('confirms an edge only to the name the occurrence spells in full', () => {
    const source = new Map([
      ['r.rb', 'def ready; end; def ready?; end\ndef a; ready?; end\n'],
      ['r.ts', 'f(ready?: T)\n'],
    ]);
    const idx: ScipIndex = {
      documents: [
        doc('r.rb', [
          occ(0, 4, 'rb p R#ready().', 1, 9),
          occ(0, 20, 'rb p R#`ready?`().', 1, 26),
          occ(1, 7, 'rb p R#`ready?`().', 0, 13),
        ]),
        // TypeScript's optional `?` is no part of the name, and not in the range.
        doc('r.ts', [occ(0, 2, 'ts p ready.', 1, 7)]),
      ],
    };
    const plain = node(0, 'method', 'R::ready', 'r.rb', 1);
    const asked = node(1, 'method', 'R::ready?', 'r.rb', 1);
    const g = {
      nodes: new Map([plain, asked, node(2, 'method', 'a', 'r.rb', 2)].map((n) => [n.id, n])),
      edges: [edge(2, 0), edge(2, 1)],
    };
    const scip = new ScipText(idx, 'utf-8', source);
    expect([...scip.symbolsOf(plain)]).toEqual(['rb p R#ready().']);
    expect([...scip.symbolsOf(asked)]).toEqual(['rb p R#`ready?`().']);
    expect([...scip.symbolsOf(node(3, 'parameter', 'ready', 'r.ts', 1))]).toEqual(['ts p ready.']);
    expect(scoreEdges(g, scip).scores.certain.raw).toEqual({ judged: 2, right: 1, precision: 0.5 });
  });
});

it('ranks causes by count', () => {
  const rows = ['x', 'y', 'y'].map((cause, i) => ({ cause, example: `e${i}` }));
  expect(ranked(rows, 1)).toEqual([
    { cause: 'y', count: 2, examples: ['e1'] },
    { cause: 'x', count: 1, examples: ['e0'] },
  ]);
});
