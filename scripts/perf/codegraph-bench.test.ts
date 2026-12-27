import { describe, expect, it } from 'bun:test';

import { codeOnly } from '../../bench/code_only.ts';
import {
  askable,
  compare,
  filesOf,
  indexed,
  order,
  pickQuestion,
} from '../../bench/codegraph_bench.ts';

describe('the CodeGraph bench', () => {
  it('lets the other tool go first every round', () => {
    expect(order(1)).toEqual(['ulsp', 'codegraph']);
    expect(order(2)).toEqual(['codegraph', 'ulsp']);
    expect(order(3)).toEqual(order(1));
  });
  it('reads what each says it indexed, and refuses an index with something missing', () => {
    const ours = 'indexed 3568 files, 68228 symbols in 11476 ms (changed 3568 files)';
    expect(indexed('ulsp', ours)).toEqual({ files: 3568, symbols: 68228 });
    const theirs = '◆  Indexed 3,031 files\n│\n●  63,061 nodes, 195,343 edges in 1m 31s';
    expect(indexed('codegraph', theirs)).toEqual({ files: 3031, symbols: 63061 });
    expect(() => indexed('codegraph', 'nothing')).toThrow('did not index everything');
    expect(() => indexed('codegraph', `${theirs}\n2 files failed`)).toThrow();
  });
  it('asks about the function called from the most files, defined once, a method last', () => {
    const sources = new Map([
      ['a.go', 'func cleanPath(p string) {}\nfunc (e *E) runTwice() { cleanPath("x") }'],
      ['b.go', 'x := cleanPath(p) // runTwice()\ny := "runTwice()"'],
      ['c.go', 'func twoOfThem() { cleanPath(p); twoOfThem(1) }'],
      ['d.go', 'func twoOfThem() {}\nfunc z() { twoOfThem(1); runTwice(2) }'],
    ]);
    expect(pickQuestion(sources)).toEqual({ name: 'cleanPath', files: ['a.go', 'b.go', 'c.go'] });
    sources.set('e.go', 'type T struct { x int }\nt := T{cleanPath: 1}');
    expect(pickQuestion(sources)).toEqual({ name: 'runTwice', files: ['d.go'] });
    sources.set('f.go', 'func lastOne() {}\nfunc y() { lastOne() }');
    expect(pickQuestion(sources)).toEqual({ name: 'lastOne', files: ['f.go'] });
    sources.set('g.rs', 'fn w() { rx.lastOne() }');
    expect(pickQuestion(sources)).toEqual({ name: 'lastOne', files: ['f.go', 'g.rs'] });
    sources.set('h.go', 'func nextOne() {}\nfunc v() { pkg.nextOne() }');
    expect(pickQuestion(sources)).toEqual({ name: 'nextOne', files: ['h.go'] });
    expect(() => pickQuestion(new Map([['a.go', 'func plain() {}']]))).toThrow('rule');
  });
  it('counts every form of a Kotlin function, so an overload is no second question', () => {
    const files = (more: string) =>
      askable(
        new Map([
          ['a.kt', `fun mergeAll(x: Int) = 1\n${more}`],
          ['b.kt', 'mergeAll(1)'],
        ]),
      ).map(({ name, home, files: calling }) => [name, home, calling]);
    expect(files('')).toEqual([['mergeAll', 'a.kt', ['b.kt']]]);
    for (const other of [
      'fun <T> mergeAll(x: T) = 1',
      'fun <K, V> Map<K, V>.mergeAll() = 1',
      'fun <reified T : Comparable<T>> Box<T>?.mergeAll() = 1',
      'suspend fun a.b.Box.mergeAll() = 1',
      'fun (() -> Unit).mergeAll() = 1',
      'fun <T> (suspend (T.() -> Unit) -> T)?.mergeAll() = 1',
      'fun Map<String, (Int) -> Unit>.mergeAll() = 1',
    ])
      expect(files(other)).toEqual([]);
    for (const none of ['fun other(x: Int): a.mergeAll', 'val f = fun (x: Int): Int = x.mergeAll'])
      expect(files(none)).toEqual([]); // read as a member, which is another use of the name
  });
  it.each([
    ['fun mergeAll(x: Int) = 1', true],
    ['fun <T> mergeAll(x: T) = 1', true],
    ['@Tested internal suspend inline fun <reified T : Any> mergeAll(x: T) = 1', true],
    ['actual fun mergeAll( |   x: Int, | ) = 1', true],
    ['fun Box.mergeAll() = 1', false],
    ['fun <T> Box<T>.mergeAll() = 1', false],
    ['fun (() -> Unit).mergeAll() = 1', false],
    ['class Box { |   fun <T> mergeAll(x: T) = 1 | }', false],
    ['class Box { fun mergeAll() = 1 }', false],
  ])('knows a Kotlin function that no class has: %s', (source, free) => {
    const [one] = askable(
      new Map([
        ['a.kt', source.replaceAll(' | ', '\n')],
        ['b.kt', 'mergeAll(1)'],
      ]),
    );
    expect(one).toMatchObject({ name: 'mergeAll', free });
  });
  it('keeps code when it drops comments and strings', () => {
    const rust = '#[test]\nfn a() { get("http://x"); } // b\n/* c */ d';
    expect(codeOnly(rust, 'a.rs').replace(/\s+/g, ' ')).toBe('#[test] fn a() { get( ); } d');
  });
  it('keeps the code between two templates that hold code', () => {
    const ts = `a(\`\${x} b\`);\nreal(c);\nd(\`\${y} e\`, \`plain(z)\`);`;
    expect(codeOnly(ts, 'a.ts')).toContain('real(c);');
    expect(codeOnly(ts, 'a.ts')).not.toContain('plain');
  });
  it('counts a call inside a template, and never one in its text or in quotes', () => {
    const files = (call: string) =>
      pickQuestion(
        new Map([
          ['a.ts', 'export function drawPoint(p) {}'],
          ['b.ts', 'drawPoint(1)'],
          ['c.ts', call],
        ]),
      ).files;
    expect(files(`const s = \`at \${drawPoint(x)} px\`;`)).toEqual(['b.ts', 'c.ts']);
    expect(files(`const s = \`\${a ? \`\${drawPoint({ x: 1 })}\` : "}"} px\`;`)).toEqual([
      'b.ts',
      'c.ts',
    ]);
    expect(files(`const s = \`drawPoint() \${x}\`;`)).toEqual(['b.ts']);
    expect(files("const s = 'drawPoint()';")).toEqual(['b.ts']);
  });
  it('keeps the code after a Rust lifetime and a backtick that opens nothing', () => {
    expect(codeOnly("fn a<'a>(x: &'a str) { get(x) }", 'a.rs')).toContain("&'a str) { get(x) }");
    expect(codeOnly(`a('"'); real(c); b('"')`, 'a.go')).toContain('real(c);');
    expect(codeOnly('a(/`/); real(c);', 'a.ts')).toContain('real(c);');
    const page = codeOnly('<a href="http://b">plain() {real(c)} text</a>', 'a.tsx');
    expect(page.replace(/\s+/g, ' ')).toBe('<a href= > {real(c)} </a>');
  });
  it.each([
    ['obj.fixedZone(1)', 'otherZone'],
    ['obj.fixedZone`1`', 'otherZone'],
    ["obj['fixedZone'](1)", 'otherZone'],
    ['(0, obj.fixedZone)(1)', 'otherZone'],
    ['fixedZone(1)', 'fixedZone'],
  ])('asks about a free function before a member with more callers: %s', (source, name) => {
    const sources = new Map([
      ['a.ts', 'function fixedZone() {}\nfunction otherZone() {}'],
      ['b.ts', source],
      ['c.ts', source],
      ['d.ts', 'otherZone(1)'],
    ]);
    expect(pickQuestion(sources).name).toBe(name);
  });
  /** Does `source` call `fixedZone`, by the text search? */
  const calls = (ext: string, source: string) => {
    const define = {
      ...{ py: 'def fixedZone(x): pass', rs: 'fn fixedZone() {}', kt: 'fun fixedZone() {}' },
    }[ext];
    const sources = new Map([
      [`a.${ext}`, define ?? 'func fixedZone() {}'],
      [`b.${ext}`, 'fixedZone(1)'],
      [`c.${ext}`, source],
    ]);
    return pickQuestion(sources).files.includes(`c.${ext}`);
  };
  it.each([
    ['py', 'fixedZone (60)'],
    ['py', '(fixedZone\n  (60))'],
    ['py', 'fixedZone \\\n  (60)'],
    ['py', 'x = y // fixedZone(60)'],
    ['py', "f'at {fixedZone(60)} px'"],
    ['py', "return'a' + fixedZone(60)"],
    ['py', "f'{x:{fixedZone(60)}}'"],
    ['py', "f'{y[1:2]} {fixedZone(60):>9}'"],
    ['py', "f'{x:{{1: fixedZone(60)}[1]}}'"],
    ['py', "f'{x:{{fixedZone(60): 1}}}'"],
    ['py', "f'\\{fixedZone(60)}'"],
    ['java', '/* a /* b */ fixedZone(1);'],
    ['go', 'a(`x\\`); fixedZone(1); b(`y`)'],
    ['go', "a('\"'); fixedZone(1); b('\"')"],
    ['kt', `val s = "at \${fixedZone(1)} px"`],
    ['swift', 'let s = "at \\(fixedZone(1)) px"'],
    ['rs', "fn a<'a>(x: &'a str) { fixedZone(x) }"],
    ['rs', 'fixedZone::<u8>\n(1)'],
    ['ts', 'fixedZone\n  (1)'],
    ['ts', 'fixedZone?.(1)'],
    ['ts', 'x.split(/`/); fixedZone(1)'],
    ['ts', 'obj.fixedZone?.(1)'],
    ['ts', 'fixedZone<(() => void) | null>(1)'],
    ['ts', 'fixedZone<{ a: { b: string } }>(1)'],
    ['ts', 'fixedZone<Map<string, { a: { b: (c: { d: E }) => F[] }; g: [H] }>>(1)'],
    ['ts', 'fixedZone<{ a: string; b: (c: number) => void }>(1)'],
    ['ts', 'fixedZone<(A & { b: string }) | null>(1)'],
    ['ts', 'a < b.length && fixedZone(1) > 2'],
    ['ts', 'let a: Promise<string>;\nconst b = fixedZone<string>(1)'],
    ['ts', 'obj.fixedZone!(1)'],
    ['ts', 'a! / fixedZone(1) / b'],
    ['ts', 'a++ / fixedZone(1) / b'],
    ['ts', '"a" / fixedZone(1) / b'],
    ['ts', 'const of = 12; of / fixedZone(1) / 2'],
    ['ts', 'const of = 12\nof / fixedZone(1) / 2'],
    ['ts', 'return of / fixedZone(1) / 2'],
    ['ts', 'for (const a of of / fixedZone(1) / 2) b(a)'],
    ['ts', 'for (; i < of / fixedZone(1) / 2; i++) {}'],
    ['ts', 'for (let i = of / fixedZone(1) / 2; i; i--) {}'],
    ['ts', 'this.#in / fixedZone(1) / 2'],
    ['ts', 'otherCall<{ a(): void }>(fixedZone(1))'],
    ['ts', 'fixedZone`1`'],
    ['ts', `obj.fixedZone\`a \${1} b\``],
    ['ts', 'new fixedZone'],
    ['ts', "obj['fixedZone'](1)"],
    ['ts', '(fixedZone as (n: number) => void)(1)'],
    ['ts', '(<any>fixedZone)(1)'],
    ['ts', '(fixedZone satisfies F)?.(1)'],
    ['ts', '(0, obj.fixedZone)(1)'],
    ['ts', '@fixedZone class A {}'],
    ['tsx', '<a href="http://b">{fixedZone(1)}</a>'],
    ['ts', 'if (a[0]! / fixedZone(1) / 2) b()'],
    ['ts', '(a) / fixedZone(1) / b'],
    ['tsx', '<b></b>; fixedZone(1); <i></i>'],
    ['tsx', `\`\${a ? \`\${fixedZone({ x: 1 })}\` : "}"} px\``],
  ])('counts the call in %s, case %#', (ext, source) => {
    expect(calls(ext, source)).toBe(true);
  });
  it.each([
    ['py', "s = 'a \\\nfixedZone(60)'"],
    ['py', "f'{{fixedZone(60)}}'"],
    ['py', '"""\nfixedZone(60)\n"""'],
    ['py', '# fixedZone(60)'],
    ['py', "f'{x:fixedZone(60)}'"],
    ['py', "f'{x!r:{w}fixedZone(60)}'"],
    ['go', 'a(`\nfixedZone(1)\n`)'],
    ['go', 'x := fixedZone\n(y)'],
    ['kt', '/* a /* b */ fixedZone(1) */'],
    ['java', '/* a /* b */ int x; // fixedZone(1)'],
    ['swift', 'let s = #"\\(fixedZone(1))"#'],
    ['rs', 'let s = r#"a "b" fixedZone(1)"#;'],
    ['rs', 'let s = "a\nfixedZone(1)";'],
    ['ts', "'fixedZone(1)'"],
    ['ts', 'const r = () => /fixedZone(1)/'],
    ['ts', 'return! /fixedZone(1)/'],
    ['ts', 'if (a) !/fixedZone(1)/.test(c)'],
    ['ts', 'for (const [a] of /fixedZone(1)/g[Symbol.matchAll](b)) c(a)'],
    ['ts', 'for await (const a of /fixedZone(1)/g.exec(b)) c(a)'],
    ['ts', 'for (a.b[0] of /fixedZone(1)/g.exec(b)) c(a)'],
    ['ts', 'if (fixedZone < 1 && b > (2)) c()'],
    ['ts', 'otherCall<{ fixedZone(): void }>(1)'],
    ['ts', 'interface A { fixedZone(): void }'],
    ['ts', 'a(fixedZone); b[fixedZone](1)'],
    ['tsx', '<b>fixedZone(1)</b>'],
    ['ts', 'class A { fixedZone() {} }'],
    ['ts', 'for (items[0].value of /fixedZone(1)/g.exec(input)) {}'],
    ['ts', 'if (a(b)) /fixedZone(1)/.test(c)'],
    ['ts', 'return /* a */ /fixedZone(1)/'],
    ['rs', 'fixedZone!(1)'],
    ['ts', `\`fixedZone(1) \${x}\``],
    ['ts', `\`\\\${fixedZone(1)}\``],
  ])('counts no call in %s, case %#', (ext, source) => {
    expect(calls(ext, source)).toBe(false);
  });
  it('gives a speed only where both answers are whole, and one answer for all rounds', () => {
    const run = (arm: 'ulsp' | 'codegraph', readyMs: number, files: string[]) => ({
      ...{ repo: 'gin', round: 1, arm, initMs: 1, readyMs, answer: { files } },
      ...{ files: 1, symbols: 1, left: 0, load: 0 },
    });
    const truth = ['a.go', 'b.go'];
    const ours = [100, 200, 300].map((ms) => run('ulsp', ms, truth));
    const theirs = [900, 1000, 1100].map((ms) => run('codegraph', ms, [...truth, 'c.go']));
    expect(compare(truth, [...ours, ...theirs])).toMatchObject({
      ulsp: { ms: 200, found: 2, missed: [] },
      codegraph: { ms: 1000, found: 2, extra: ['c.go'] },
      times: 5,
    });
    const part = ['a.go'];
    expect(compare(truth, [run('ulsp', 100, part), ...theirs]).times).toBeUndefined();
    expect(compare(truth, [...ours, run('codegraph', 900, part)]).times).toBeUndefined();
    expect(() => compare(truth, [...ours, run('ulsp', 100, part), ...theirs])).toThrow('round 4');
    const comma = [run('ulsp', 100, truth), run('ulsp', 100, ['a.go,b.go'])];
    expect(() => compare(truth, [...comma, ...theirs])).toThrow('round 2');
  });
  it('takes whole answers only, and counts what ulsp proved', () => {
    const ulsp = (pending: number) =>
      JSON.stringify({
        data: {
          index: { pending_files: pending },
          truncated: false,
          incoming: [
            { path: 'b.go', provenance: 'resolved' },
            { path: 'a.go', provenance: 'resolved' },
            { path: 'b.go', provenance: 'resolved' },
            { path: 'c.go', provenance: 'heuristic' },
          ],
        },
      });
    expect(filesOf('ulsp', ulsp(0))).toEqual({
      files: ['a.go', 'b.go', 'c.go'],
      proven: ['a.go', 'b.go'],
    });
    expect(() => filesOf('ulsp', ulsp(3))).toThrow('not whole');
    const theirs = (truncated: boolean) =>
      JSON.stringify({ truncated, callers: [{ filePath: 'b.go' }, { filePath: 'b.go' }] });
    expect(filesOf('codegraph', theirs(false))).toEqual({ files: ['b.go'] });
    expect(() => filesOf('codegraph', theirs(true))).toThrow('cut');
  });
});
