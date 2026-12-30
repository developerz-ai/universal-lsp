import { describe, expect, it } from 'bun:test';
import { readdirSync, realpathSync } from 'node:fs';
import { join } from 'node:path';

import { scratchDir } from '../lib/scratch.ts';
import { callersOf, draw, linkPackages, type Question, questions, tally } from './callers.ts';
import type { ScipIndex } from './scip-decode.ts';

const at = (source: string, name: string, nth = 0) => {
  const lines = source.split('\n');
  const places = lines.flatMap((text, line) =>
    [...text.matchAll(new RegExp(`\\b${name}\\b`, 'g'))].map((m) => ({ line, character: m.index })),
  );
  const { line, character } = places[nth] as { line: number; character: number };
  return { line, character, end: character + name.length };
};

/** Two files: the first defines, the second uses. */
function made(
  first: string,
  second: string,
  uses: [symbol: string, name: string, nth?: number][],
  path = 'b.ts',
) {
  const define = (symbol: string, name: string) => ({ ...at(first, name), symbol, roles: 1 });
  const index: ScipIndex = {
    documents: [
      {
        path: 'a.ts',
        encoding: 'utf-16',
        occurrences: [
          define('p a.ts/run().', 'run'),
          define('p a.ts/walk.', 'walk'),
          define('p a.ts/limit.', 'limit'),
        ],
      },
      {
        path,
        encoding: 'utf-16',
        occurrences: uses.map(([symbol, name, nth]) => ({
          ...at(second, name, nth),
          symbol,
          roles: 0,
        })),
      },
    ],
  };
  const source = new Map(Object.entries({ 'a.ts': first, [path]: second }));
  return questions(index, source);
}
const FIRST = 'function run() {}\nconst walk = async (n) => n;\nconst limit = 3;';

describe('bin/qa callers', () => {
  it('asks about functions, also those a const holds, and tells a call from another use', () => {
    const asked = made(FIRST, 'import { run, walk } from "./a";\nwalk<number>(1);\nit(run);', [
      ['p a.ts/run().', 'run'],
      ['p a.ts/run().', 'run', 1],
      ['p a.ts/walk.', 'walk'],
      ['p a.ts/walk.', 'walk', 1],
    ]);
    expect(asked.map(({ name, calls, uses }) => [name, [...calls], [...uses]])).toEqual([
      ['run', [], ['b.ts']],
      ['walk', ['b.ts'], ['b.ts']],
    ]);
  });

  it('sees a call behind a comment and over several lines', () => {
    const second = 'run /* now */ ();\nwalk<\n  number, // of them\n>(1);\nrun\n';
    const uses: [string, string][] = [
      ['p a.ts/run().', 'run'],
      ['p a.ts/walk.', 'walk'],
    ];
    expect(made(FIRST, second, uses).map(({ calls }) => [...calls])).toEqual([['b.ts'], ['b.ts']]);
    const last = made(FIRST, second, [['p a.ts/run().', 'run', 1]]);
    expect(last.map(({ calls }) => [...calls])).toEqual([[], []]);
  });

  it.each([
    ['a number', '(1 + 2)', false],
    ['a product', '(1 + 2) * walk(3)', false],
    ['a cast', '<Limit>(1 + 2)', false],
    ['parameters over lines', '(n = (1), {\n  m,\n}: Many): n is Limit => n', true],
    ['type parameters', 'async <T,>(n: T) => n', true],
    ['the word', 'async function () {}', true],
    ['a string with a parenthesis', '(s = ")") => s', true],
    ['a string with an address', '(url = "https://a.b") => url', true],
    ['a function in brackets', '((n) => n) as Walk', true],
    ['a type that is a function', '(<(n: number) => number>walk)', false],
  ])('asks about a const by what it holds: %s', (_, held, is) => {
    const first = `function run() {}\nconst walk = 1;\nconst limit = ${held};`;
    expect(made(first, '', []).some(({ name }) => name === 'limit')).toBe(is);
  });

  it.each([
    ['a type argument that is a function', 'run<(n: number) => void>()', true],
    ['one that may be missing', 'x.run?.()', true],
    ['one that is there, it says', 'x.run!()', true],
    ['made with new', 'new run()', true],
    ['its own argument', 'it(run)', false],
    ['compared', 'run < (1)', false],
    ['in a string before', '"//"; run()', true],
    ['the method of an object', 'const o = { run() {} }', false],
  ])('tells a call by the syntax: %s', (_, second, is) => {
    const [asked] = made(FIRST, second, [['p a.ts/run().', 'run']]);
    expect(asked?.calls.has('b.ts')).toBe(is);
  });

  it.each([
    ['its name', 'run (1)', true],
    ['a name in brackets', '(run)()', true],
    ['more of them, and a module', 'x = await (( lib.sub.run ) ) (1)', true],
    ['behind a word that is no name', 'return(run)()', true],
    ['an argument, of what is called then', 'it(run)()', false],
    ['the same behind a subscript', 'all[0](run)()', false],
    ['one of two', '(run or walk)()', false],
    ['a value in brackets', '(run)', false],
  ])('tells a call in Python by what stands around the name: %s', (_, second, is) => {
    const [asked] = made(FIRST, second, [['p a.ts/run().', 'run']], 'b.py');
    expect([asked?.calls.has('b.py'), asked?.uses.has('b.py')]).toEqual([is, true]);
  });

  it('counts what a method overrides, or is overridden by, as a use and as no call', () => {
    const symbol = 'p a.ts/run().';
    const index: ScipIndex = {
      documents: [
        {
          path: 'a.ts',
          encoding: 'utf-16',
          occurrences: [{ ...at('run() {}', 'run'), symbol, roles: 1 }],
        },
        {
          path: 'b.ts',
          encoding: 'utf-16',
          occurrences: [{ ...at('x.run()', 'run'), symbol: 'p c.ts/Base#run().', roles: 0 }],
        },
      ],
      implementations: new Map([[symbol, ['p c.ts/Base#run().']]]),
    };
    const source = new Map(Object.entries({ 'a.ts': 'run() {}', 'b.ts': 'x.run()' }));
    const [asked] = questions(index, source);
    expect([[...(asked?.calls ?? [])], [...(asked?.uses ?? [])]]).toEqual([[], ['b.ts']]);
  });

  const question = (name: string, calls: string[], uses = calls): Question => ({
    ...{ name, path: `${name}.ts`, symbol: name },
    ...{ calls: new Set(calls), uses: new Set(uses) },
  });

  it('links the packages of a repository to each other, and no name that leads out of it', async () => {
    using scratch = scratchDir('ulsp-callers-');
    const packages = { 'a/package.json': '@x/a', 'b/package.json': 'b', 'c/package.json': '../c' };
    for (const [path, name] of Object.entries(packages))
      await Bun.write(join(scratch.dir, path), JSON.stringify({ name }));
    await linkPackages(scratch.dir, ['package.json', ...Object.keys(packages)]);
    const linked = join(scratch.dir, 'node_modules');
    expect(readdirSync(linked).sort()).toEqual(['@x', 'b']);
    expect(realpathSync(join(linked, '@x/a'))).toBe(realpathSync(join(scratch.dir, 'a')));
  });

  it('takes no method that overrides the function for one that calls it', () => {
    const incoming = [
      { path: 'a.py', name: 'run', edge: 'calls' },
      { path: 'b.py', name: 'stop', edge: 'overrides' },
      { path: 'c.py', name: 'halt', edge: 'overrides_candidate' },
    ];
    expect([...callersOf({ incoming })]).toEqual(['a.py']);
  });

  it('draws the same questions for a seed, half of them about what no other file uses', () => {
    const all = [
      ...Array.from({ length: 20 }, (_, i) => question(`called${i}`, ['x.ts'])),
      ...Array.from({ length: 20 }, (_, i) => question(`unused${i}`, [])),
      question('imported', [], ['x.ts']),
    ];
    const names = (seed: number) => draw(all, 5, seed).map(({ name }) => name);
    expect(names(1)).toEqual(names(1));
    expect(names(1)).not.toEqual(names(2));
    expect(names(1).map((name) => name.replace(/\d+/, ''))).toEqual([
      ...Array(5).fill('called'),
      ...Array(5).fill('unused'),
    ]);
  });

  it('counts a caller found, a file without any use wrong, and one that defines it or was not read not', () => {
    const q = question('f', ['b.ts', 'c.ts'], ['b.ts', 'c.ts', 'index.ts']);
    const read = new Set(['f.ts', 'b.ts', 'c.ts', 'index.ts', 'other.ts']);
    const files = new Set(['f.ts', 'b.ts', 'index.ts', 'other.ts', 'unread.ts']);
    const none = { q: question('g', []), files: new Set<string>() };
    const unknown = { q: question('h', ['b.ts']), files: null };
    expect(tally([{ q, files }, none, unknown], read)).toEqual({
      ...{ calls: 3, found: 1, named: 3, wrong: 1 },
      ...{ exact: 1, unknown: 1 },
    });
  });
});
