/**
 * The C++ rules of adjusted certain-edge precision. Every rule has a near miss: an edge
 * that looks like the one it allows, and stays wrong.
 */
import { describe, expect, it } from 'bun:test';

import { withoutArguments } from './scip-cxx.ts';
import { scoreEdges } from './scip-edges.ts';
import { type GraphNode, ScipText } from './scip-text.ts';

const CXX = 'cxx . . $ ';

/** A file written as source, `$sym$`s before a name: `D:` a definition, `R:` a reference. */
function parse(path: string, marked: string) {
  const occurrences: ScipOcc[] = [];
  const source = marked
    .split('\n')
    .map((text, line) => {
      let out = text;
      for (let m = MARK.exec(out); m; m = MARK.exec(out)) {
        out = out.replace(m[0], '');
        const end = m.index + (/^(?:\$[^$]+\$)*(\w+)/.exec(out.slice(m.index))?.[1]?.length ?? 0);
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
  const edges = [{ from: 0, to: 1, kind, provenance: 'resolved', candidates: 0, certain: true }];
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

  it('marks every line of nested branches, and only of those SCIP saw nothing in', () => {
    const deep = (n: number, text: string): string =>
      n === 0 ? text : `#if A${n}\n  x;\n${deep(n - 1, text)}\n  x;\n#endif`;
    expect(run(deep(40, '  f();')).unseen).toBe(1);
    expect(run(`#if A\n  $R:h().$h();\n${deep(40, '  f();')}\n#endif`).unseen).toBe(1);
    expect(run(`#if A\n  f();\n#  if B\n  $R:h().$h();\n#  endif\n#endif`).unseen).toBe(0);
    expect(run(`${deep(2, '  f();')}\n  f();`).unseen).toBe(0);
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

it('looks a member of a template up by its own name, not by that of the template', () => {
  expect(withoutArguments('formatter<std::tm, Char>::format')).toBe('formatter::format');
  expect(withoutArguments('A<B<R(Args...)>, I>::f')).toBe('A::f');
  expect(['A::operator<', 'A::operator<<', 'A::operator<=>'].map(withoutArguments)).toEqual([
    'A::operator<',
    'A::operator<<',
    'A::operator<=>',
  ]);
  // `f` is used in the text of a macro only. `box`, which was looked for, is used outside it.
  const certain = scoreOne(
    { 'a.cc': 'void $D:box#f().$f() {}\nvoid $D:g().$g() {\n#define CALL f()\n  box();\n}' },
    [
      ['function', 'g', 'a.cc', 2, 99],
      ['method', 'box<std::tm, C>::f', 'a.cc', 1],
    ],
  );
  expect(certain.macroBody).toBe(1);
});

describe('macro bodies: every use is in the text of a #define', () => {
  const run = (body: string) =>
    scoreOne({ 'a.cc': `void $D:f().$f() {}\nvoid $D:g().$g() {\n${body}\n}` }, [
      ['function', 'g', 'a.cc', 2, 99],
      ['function', 'f', 'a.cc', 1],
    ]);

  it('counts it, and leaves raw and adjusted as they are', () => {
    for (const body of [
      '#define CALL f()',
      '  $R:h().$h();\n#  define CALL(x) \\\n    h(x); \\\n    f()\n  $R:h().$h();',
      '#define A f() // f\n#define B f()',
    ]) {
      const certain = run(body);
      expect(certain.macroBody).toBe(1);
      expect(certain.adjusted).toEqual(WRONG);
      expect(certain.outsideMacros).toEqual({ judged: 0, right: 0, precision: 0 });
      expect(certain.opinion?.judged).toBe(0); // not judged there, which is not right
    }
  });

  it('leaves one SCIP confirms there out too, where the macro is expanded', () => {
    const { source, doc } = parse('a.cc', 'void $D:f().$f();\n#define CALL $R:f().$f()\nCALL;');
    const scip = new ScipText({ documents: [doc] }, 'utf-8', new Map([['a.cc', source]]));
    const node = (id: number, kind: string, name: string, line: number): [number, GraphNode] => [
      id,
      { id, kind, name, path: 'a.cc', line, end_line: line },
    ];
    const nodes = new Map([node(0, 'macro', 'CALL', 2), node(1, 'function', 'f', 1)]);
    const edges = [
      { from: 0, to: 1, kind: 'calls', provenance: 'resolved', candidates: 0, certain: true },
    ];
    expect(scoreEdges({ nodes, edges }, scip).scores.certain).toMatchObject({
      raw: RIGHT,
      opinion: RIGHT,
      outsideMacros: { judged: 0, right: 0 },
      macroBody: 0,
      macroConfirmed: 1,
    });
  });

  it('keeps one with a use outside them, or with none', () => {
    for (const body of [
      '#define CALL f()\n  f();',
      '#define CALL \\\n  h()\n  f();', // the line after the body
      '#define CALL f()\n  $R:other#f().$f();',
      '#define CALL h()',
      '  assert(f());', // a macro's argument is live text
    ]) {
      const certain = run(body);
      expect(certain.macroBody).toBe(0);
      expect(certain.outsideMacros).toEqual(WRONG);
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
      'void m(int n, C);',
      'void m(C);',
      'static void m(C);',
      '$D:C#m().$m() { return sizeof(C); }',
      // A built-in type's functional cast is no macro: bool, int and the rest.
      '$D:C#m().$m() { return bool(sizeof(C)); }',
      '$D:C#m().$m() { return unsigned(alignof(C)); }',
      '$D:C#m().$m() { x = double(sizeof(C)); }',
    ]) {
      const certain = run(`class $D:C#$C {\n  ${body}\n};`, method, cls);
      expect(certain.adjustments.own_class).toBe(1);
      expect(certain.adjusted).toEqual(RIGHT);
    }
    const special = 'class $D:C#$C<T*> {\n  void m(const C& o);\n};';
    expect(run(special, method, ['class', 'C<T*>', 'a.h', 1, 3]).adjusted).toEqual(RIGHT);
    const nested = 'class $D:C#$C {\n  struct $D:C#N#$N { void get(C& c); };\n};';
    expect(run(nested, method, cls, ['struct', 'C::N', 'a.h', 2]).adjusted).toEqual(RIGHT);
  });

  it('stays wrong when the only such use was not compiled', () => {
    const body = '  void m() {\n    other::C* q;\n#if 0\n    C* p;\n#endif\n  }';
    const from: Node = ['method', 'C::m', 'a.h', 2, 7];
    const certain = run(`class $D:C#$C {\n${body}\n};`, from, ['class', 'C', 'a.h', 1, 8]);
    expect(certain).toMatchObject({ unseen: 0, adjusted: WRONG });
  });

  it('stays wrong in a macro that began on an earlier line', () => {
    const text = 'class $D:C#$C {\n  void m() {\n    IGNORE(x,\n           C);\n  }\n};';
    const certain = run(text, ['method', 'C::m', 'a.h', 2, 5], ['class', 'C', 'a.h', 1, 6]);
    expect(certain.adjusted).toEqual(WRONG);
  });

  it('asks only the classes between the two, past any number beside them', () => {
    // C (1..) holds siblings S0.., then N: `head`, then D, which holds the method.
    const asked = (head: string) => {
      const siblings = Array.from({ length: 50 }, (_, i) => `  struct S${i} : other::C {};`);
      const text = ['class $D:C#$C {', ...siblings, `  ${head} {`, '  struct D {'];
      text.push('    void m(C& c);', '  };', '  };', '  struct T : other::C {};', '};');
      const classes = siblings.map((_, i): Node => ['class', `C::S${i}`, 'a.h', i + 2]);
      return run(
        text.join('\n'),
        ['method', 'C::N::D::m', 'a.h', 54],
        ['class', 'C', 'a.h', 1, 58],
        ['class', 'C::T', 'a.h', 57],
        ...classes,
        ['class', 'C::N::D', 'a.h', 53, 55],
        ['class', 'C::N', 'a.h', 52, 56],
      ).adjusted;
    };
    expect(asked('struct N')).toEqual(RIGHT);
    expect(asked('struct N : other::C')).toEqual(WRONG);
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
      'void m() { IGNORE(C); }', // whatever the macro makes of it
      'IGNORE(int, /* why */ C);',
      'void m() { ignore(1, C); }',
      // #256: a lower-case macro inside an expression, where no declaration can be.
      'void m() { int x = ignore(C); }',
      'bool m() { return drop(1, C); }',
      'void m() { if (!ignore(C)) {} }',
      'void m() { f(1, ignore(C)); }',
      'void m() { x = a && ignore(C); }',
      'DISALLOW_COPY(C);',
      'CHECK(sizeof(C) == 8);',
      'void m($R:other#C#$C& c);', // SCIP says which
      'void m(); // C',
    ]) {
      const certain = run(`class $D:C#$C {\n  ${body}\n};`, method, cls);
      expect([body, certain.adjusted]).toEqual([body, WRONG]);
    }
  });

  it('stays wrong when a discarded argument is returned on its own line', () => {
    const text = 'class $D:C#$C {\n  bool m() {\n    return drop(1, C);\n  }\n};';
    const certain = run(text, ['method', 'C::m', 'a.h', 2, 4], ['class', 'C', 'a.h', 1, 5]);
    expect([certain.adjusted, certain.adjustments.own_class]).toEqual([WRONG, 0]);
  });

  // #267: a lower-case macro's argument need not be a declaration, even when compound.
  it('stays wrong anywhere in the argument of an undefined lower-case macro', () => {
    for (const body of [
      'void m() { ignore(C + 1); }',
      'void m() { drop(C * 2, 1); }',
      'void m() { ignore(1 + C); }',
      'void m() { ignore(C{}); }',
      'void m() { if (x) ignore(C + 1); }',
      'void m() { while (x) drop(C + 1, 2); }',
    ]) {
      const certain = run(`class $D:C#$C {\n  ${body}\n};`, method, cls);
      expect([body, certain.adjusted, certain.adjustments.own_class]).toEqual([body, WRONG, 0]);
    }
  });

  // #380: the source defines the macro, so whatever its argument spells may be dropped.
  it('stays wrong in the argument of a macro some file defines, whatever its case', () => {
    const use = (body: string, macro: string) => ({
      'a.h': `class $D:C#$C {\n  ${body}\n};`,
      'm.h': macro,
    });
    const define = '#  define ignore(...) 0';
    for (const body of ['void m() { ignore(C{} + 1); }', 'void m() { if (ignore(1, new C)) {} }']) {
      expect([body, scoreOne(use(body, define), [method, cls], 'references').adjusted]).toEqual([
        body,
        WRONG,
      ]);
      // A function of that name evaluates what it is given, and an object macro takes nothing.
      for (const other of ['int ignore(int);', '#define ignore 0'])
        expect([body, scoreOne(use(body, other), [method, cls], 'references').adjusted]).toEqual([
          body,
          RIGHT,
        ]);
    }
  });

  it('stays wrong in the base clause, and under a nested class of or from that name', () => {
    const base = 'struct $D:C#$C\n  : Base<typename C<N / 2>::type> {\n};';
    expect(run(base, ['class', 'C', 'a.h', 1, 3], cls).adjusted).toEqual(WRONG);
    const derived = 'class $D:C#$C {\n  struct $D:C#N#$N : other::C { void m(C& c); };\n};';
    expect(run(derived, method, cls, ['struct', 'C::N', 'a.h', 2]).adjusted).toEqual(WRONG);
  });
});

describe('using: SCIP stops at a using-declaration of the target', () => {
  /** `named`: the symbol SCIP refers to at the declaration, beside the one it declares. */
  const files = (using: string, scope = 'n/', named = 'n/in/') => ({
    'a.h':
      'namespace $D:n/$n { namespace $D:n/in/$in { void $D:n/in/f(1a).$f(int); } }\n' +
      'namespace $D:n/out/$out { void $D:n/out/f(1a).$f(int); }\n' +
      'namespace $D:in/$in { void $D:in/f(1a).$f(int); }',
    'b.cc': `${using.replace('f;', () => `$D:${scope}f(1a).$$R:${named}f(1a).$f;`)}\nvoid g() { $R:${scope}f(1a).$f(1); }`,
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

  it('follows it into an inline namespace, which only SCIP names', () => {
    const files = (named: string) => ({
      'a.h':
        'namespace $D:n/$n { inline namespace $D:n/v1/$v1 { void $D:n/v1/f(1a).$f(int); } }\n' +
        'namespace $D:n/old/$old { void $D:n/old/f(1a).$f(int); }\n' +
        'namespace $D:m/$m { void $D:m/f(1a).$f(int); }',
      'b.cc': `using n::$D:f(1a).$$R:${named}f(1a).$f;\nvoid g() { $R:f(1a).$f(1); }`,
    });
    expect(run(files('n/v1/')).adjusted).toEqual(RIGHT);
    expect(run(files('n/v1/'), 2).adjusted).toEqual(WRONG); // the other version
    expect(run(files('m/'), 3).adjusted).toEqual(WRONG); // nothing `n::f` leads to
    expect(run(files('n/C#'), 1).adjusted).toEqual(WRONG); // a class is no namespace

    const nested = {
      'a.h':
        'namespace n { inline namespace v1 { namespace in { void $D:n/v1/in/f(1a).$f(int); } } }',
      'b.cc': `using n::in::$D:f(1a).$$R:n/v1/in/f(1a).$f;\nvoid g() { $R:f(1a).$f(1); }`,
    };
    expect(run(nested).adjusted).toEqual(RIGHT);
    const other = { ...nested, 'b.cc': nested['b.cc'].replace('n::in', 'in::n') };
    expect(run(other).adjusted).toEqual(WRONG); // SCIP's path is not the one in the source
  });

  it('stays wrong for a declaration of a different target', () => {
    expect(run(files('using out::f;', 'n/', 'n/out/')).adjusted).toEqual(WRONG);
    expect(run(files('using ::in::f;', 'n/', 'in/')).adjusted).toEqual(WRONG);
    expect(run(files('using in::f;', 'n/'), 3).adjusted).toEqual(WRONG); // the outer `in`
    expect(run(files('using in::f;', 'x/', 'in/')).adjusted).toEqual(WRONG); // the same, from x
  });

  it('stays wrong where SCIP binds the declaration elsewhere, or does not say', () => {
    // `n::in` is declared after it, so it means `::in`.
    expect(run(files('using in::f;', 'n/', 'in/')).adjusted).toEqual(WRONG);
    const silent = files('using in::f;');
    silent['b.cc'] = silent['b.cc'].replace('$R:n/in/f(1a).$', '');
    expect(run(silent).adjusted).toEqual(WRONG);
  });

  it('stays wrong for a declaration beside the one SCIP means', () => {
    const text = {
      'a.h': files('')['a.h'],
      'b.cc':
        'using ::in::$D:f(1a).$$R:in/f(1a).$f; namespace n { void $D:n/f(1a).$f(int); }\n' +
        'void g() { n::$R:n/f(1a).$f(1); }',
    };
    expect(run(text, 3).adjusted).toEqual(WRONG);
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
