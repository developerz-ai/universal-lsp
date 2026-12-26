import { describe, expect, it } from 'bun:test';

import { codeOnly, filesOf, indexed, order, pickQuestion } from '../../bench/codegraph_bench.ts';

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
  it('keeps code when it drops comments and strings', () => {
    const rust = '#[test]\nfn a() { get("http://x"); } // b\n/* c */ `a\nb` d';
    expect(codeOnly(rust, 'a.rs').replace(/\s+/g, ' ')).toBe('#[test] fn a() { get( ); } d');
  });
  it('keeps the code between two templates that hold code', () => {
    const ts = 'a(`${x} b`);\nreal(c);\nd(`${y} e`, `plain(z)`);';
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
    expect(files('const s = `at ${drawPoint(x)} px`;')).toEqual(['b.ts', 'c.ts']);
    expect(files('const s = `${a ? `${drawPoint({ x: 1 })}` : "}"} px`;')).toEqual([
      'b.ts',
      'c.ts',
    ]);
    expect(files('const s = `drawPoint() ${x}`;')).toEqual(['b.ts']);
    expect(files("const s = 'drawPoint()';")).toEqual(['b.ts']);
  });
  it('keeps the code after a Rust lifetime and a backtick that opens nothing', () => {
    expect(codeOnly("fn a<'a>(x: &'a str) { get(x) }", 'a.rs')).toContain("&'a str) { get(x) }");
    expect(codeOnly(`a('"'); real(c); b('"')`, 'a.go')).toContain('real(c);');
    expect(codeOnly('a(/`/); real(c);', 'a.ts')).toContain('real(c);');
  });
  it('counts a call with a space before its parenthesis', () => {
    const sources = new Map([
      ['a.py', 'def fixed_zone (offset):\n  pass'],
      ['b.py', 'fixed_zone (60)'],
    ]);
    expect(pickQuestion(sources)).toEqual({ name: 'fixed_zone', files: ['b.py'] });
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
    expect(filesOf('ulsp', ulsp(0))).toEqual({ files: ['a.go', 'b.go', 'c.go'], proven: 2 });
    expect(() => filesOf('ulsp', ulsp(3))).toThrow('not whole');
    const theirs = (truncated: boolean) =>
      JSON.stringify({ truncated, callers: [{ filePath: 'b.go' }, { filePath: 'b.go' }] });
    expect(filesOf('codegraph', theirs(false))).toEqual({ files: ['b.go'] });
    expect(() => filesOf('codegraph', theirs(true))).toThrow('cut');
  });
});
