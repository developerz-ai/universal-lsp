/**
 * The C++ rules of adjusted certain-edge precision. Every rule has a near miss: an edge
 * that looks like the one it allows, and stays wrong.
 */
import { describe, expect, it } from 'bun:test';

import { type GraphNode, ScipText, scoreEdges } from './scip-edges.ts';

const CXX = 'cxx . . $ ';

/** A file written as source, `$sym$` before a name: `D:` a definition, `R:` a reference. */
function parse(path: string, marked: string) {
  const occurrences: ScipOcc[] = [];
  const source = marked
    .split('\n')
    .map((text, line) => {
      let out = text;
      for (let m = MARK.exec(out); m; m = MARK.exec(out)) {
        out = out.replace(m[0], '');
        const end = m.index + (/^\w+/.exec(out.slice(m.index))?.[0].length ?? 0);
        const symbol = `${m[2] ?? CXX}${m[3]}`;
        occurrences.push({ line, character: m.index, end, symbol, roles: m[1] === 'D' ? 1 : 0 });
      }
      return out;
    })
    .join('\n');
  return { source, doc: { path, encoding: 'utf-8' as const, occurrences } };
}
const MARK = /\$([DR]):(rb )?([^$]+)\$/;
interface ScipOcc {
  line: number;
  character: number;
  end: number;
  symbol: string;
  roles: number;
}

type Node = [kind: string, name: string, path: string, line: number, end?: number];

/** Score one certain edge from the first node to the second; the rest are only there. */
function scoreOne(files: Record<string, string>, nodes: Node[], kind = 'calls') {
  const parsed = Object.entries(files).map(([path, text]) => parse(path, text));
  const scip = new ScipText(
    { documents: parsed.map((p) => p.doc) },
    'utf-8',
    new Map(parsed.map((p) => [p.doc.path, p.source])),
  );
  const all = nodes.map(([k, name, path, line, end = line], id): [number, GraphNode] => [
    id,
    { id, kind: k, name, path, line, end_line: end },
  ]);
  const edges = [{ from: 0, to: 1, kind, provenance: 'resolved', certain: true }];
  const { certain } = scoreEdges({ nodes: new Map(all), edges }, scip).scores;
  expect(certain.raw).toEqual({ judged: 1, right: 0, precision: 0 }); // raw never moves
  return certain;
}
const WRONG = { judged: 1, right: 0, precision: 0 };
const RIGHT = { judged: 1, right: 1, precision: 1 };

describe('unseen: every use is in a branch SCIP never saw', () => {
  const run = (body: string) =>
    scoreOne({ 'a.cc': `void $D:f().$f() {}\nvoid $D:g().$g() {\n${body}\n}` }, [
      ['function', 'g', 'a.cc', 2, 99],
      ['function', 'f', 'a.cc', 1],
    ]);

  it('does not judge it in adjusted, and reports it', () => {
    for (const body of [
      '#ifdef _WIN32\n  f();\n#endif',
      '  $R:h().$h();\n#if A\n  $R:h().$h();\n#else\n  f(); // f\n#endif\n  // f() "f"\n  h("f");',
      '#if A\n#  if B\n  f();\n#  endif\n#endif',
    ]) {
      const certain = run(body);
      expect(certain.unseen).toBe(1);
      expect(certain.adjusted).toEqual({ judged: 0, right: 0, precision: 0 });
    }
  });

  it('stays wrong when the name is also used outside such a branch', () => {
    for (const body of [
      '#ifdef _WIN32\n  f();\n#endif\n  f();', // after it
      '#if A\n  $R:h().$h();\n  f();\n#else\n  f();\n#endif', // in the branch SCIP did see
      '#if A\n  f();\n#endif\n  $R:other#f().$f();', // SCIP saw another `f`
      '  h();', // the name is nowhere
    ]) {
      const certain = run(body);
      expect(certain.unseen).toBe(0);
      expect(certain.adjusted).toEqual(WRONG);
    }
  });
});

describe("own_class: a class's own name inside its body", () => {
  const run = (text: string, from: Node, to: Node, ...rest: Node[]) =>
    scoreOne({ 'a.h': text }, [from, to, ...rest], 'references');
  const method: Node = ['method', 'C::m', 'a.h', 2];
  const cls: Node = ['class', 'C', 'a.h', 1, 3];

  it('counts a use SCIP records nothing at, in a method, a constructor or a nested class', () => {
    for (const body of [
      'void m(const C& o);',
      '$D:C#C().$C(C&& o);',
      'static C* m();',
      '$D:C#m().$m() { return static_cast<C&>(x); }',
      'DISALLOW_COPY(C);',
    ]) {
      const certain = run(`class $D:C#$C {\n  ${body}\n};`, method, cls);
      expect(certain.adjustments.own_class).toBe(1);
      expect(certain.adjusted).toEqual(RIGHT);
    }
    const special = 'class $D:C#$C<T*> {\n  void m(const C& o);\n};';
    expect(run(special, method, ['class', 'C<T*>', 'a.h', 1, 3]).adjusted).toEqual(RIGHT);
    const nested = 'class $D:C#$C {\n  struct $D:C#N#$N { void get(C& c); };\n};';
    expect(run(nested, method, cls, ['class', 'C::N', 'a.h', 2]).adjusted).toEqual(RIGHT);
  });

  it("stays wrong inside another class's body", () => {
    const text = 'class $D:C#$C {};\nclass $D:E#$E { void m(C& c); };';
    const to: Node = ['class', 'C', 'a.h', 1];
    const certain = run(text, ['method', 'E::m', 'a.h', 2], to, ['class', 'E', 'a.h', 2]);
    expect(certain.adjusted).toEqual(WRONG);
  });

  it('stays wrong where the name may be another thing', () => {
    for (const body of [
      'void m(other::C& c);', // qualified
      'void m(int C);', // a parameter
      'template <typename C> void m();', // a template parameter
      'void m(Foo& C);',
      '$D:C#C().$C();', // the constructor's own name
      'using C = int;',
      'void m($R:other#C#$C& c);', // SCIP says which
      'void m(); // C',
    ]) {
      const certain = run(`class $D:C#$C {\n  ${body}\n};`, method, cls);
      expect([body, certain.adjusted]).toEqual([body, WRONG]);
    }
  });

  it('stays wrong in the base clause, and under a nested class of or from that name', () => {
    const base = 'struct $D:C#$C\n  : Base<typename C<N / 2>::type> {\n};';
    expect(run(base, ['class', 'C', 'a.h', 1, 3], cls).adjusted).toEqual(WRONG);
    const derived = 'class $D:C#$C {\n  struct $D:C#N#$N : other::C { void m(C& c); };\n};';
    expect(run(derived, method, cls, ['class', 'C::N', 'a.h', 2]).adjusted).toEqual(WRONG);
  });
});

describe('using: SCIP stops at a using-declaration of the target', () => {
  const files = (using: string, scope = 'n/') => ({
    'a.h':
      'namespace $D:n/$n { namespace $D:n/in/$in { void $D:n/in/f(1a).$f(int); } }\n' +
      'namespace $D:n/out/$out { void $D:n/out/f(1a).$f(int); }\n' +
      'namespace $D:in/$in { void $D:in/f(1a).$f(int); }',
    'b.cc': `${using.replace('f;', `$D:${scope}f(1a).$f;`)}\nvoid g() { $R:${scope}f(1a).$f(1); }`,
  });
  const run = (text: Record<string, string>, line = 1) =>
    scoreOne(text, [
      ['function', 'g', 'b.cc', 2],
      ['function', 'f', 'a.h', line],
    ]);

  it('follows it, its qualifier looked up from the innermost namespace out', () => {
    for (const [using, scope] of [
      ['using in::f;', 'n/'],
      ['using n::in::f;', ''],
      ['using ::n::in::f;', 'n/'],
    ] as const) {
      const certain = run(files(using, scope));
      expect(certain.adjustments.using).toBe(1);
      expect(certain.adjusted).toEqual(RIGHT);
    }
  });

  it('stays wrong for a declaration of a different target', () => {
    expect(run(files('using out::f;')).adjusted).toEqual(WRONG);
    expect(run(files('using ::in::f;')).adjusted).toEqual(WRONG);
    expect(run(files('using in::f;', 'n/'), 3).adjusted).toEqual(WRONG); // the outer `in`
    expect(run(files('using in::f;', 'x/')).adjusted).toEqual(WRONG); // the same, from x
  });

  it('stays wrong for another overload, an alias, and a plain function', () => {
    const text = files('using in::f;');
    const overload = { ...text, 'b.cc': text['b.cc'].replaceAll('1a', '2b') };
    expect(run(overload).adjusted).toEqual(WRONG);
    expect(run(files('using $D:n/f(1a).$f = in::f;')).adjusted).toEqual(WRONG);
    expect(run(files('void f;')).adjusted).toEqual(WRONG);
  });
});

it('holds for scip-clang alone', () => {
  const text = 'class $D:rb C#$C {\n#if A\n  void m(C& c);\n#endif\n};';
  const nodes: Node[] = [
    ['method', 'C::m', 'a.h', 3],
    ['class', 'C', 'a.h', 1, 5],
  ];
  const certain = scoreOne({ 'a.h': text }, nodes, 'references');
  expect(certain).toMatchObject({ unseen: 0, adjusted: WRONG });
});
