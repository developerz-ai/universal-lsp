import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from '../lib/git.ts';
import { families, handleAt, judge, linesOf, OPEN, parsePreview, subjects } from './renames.ts';
import type { ScipIndex } from './scip-decode.ts';

const PREVIEW = `status: preview
summary: open → zzopen #1 (a.ts:1): 3 edits in 2 files planned; nothing written; 1 use is not proven to mean this symbol, so apply is refused
index: epoch 1

--- a/a.ts
+++ b/a.ts
@@ -1,2 +1,2 @@
-export function open() { return 1; }
+export function zzopen() { return 1; }
 --- a/no-file.ts
--- a/use.ts
+++ b/use.ts
@@ -3,2 +3,2 @@
 const x = 1;
-open();
+zzopen();

candidate uses, the receiver's type is not proven (1):
- use.ts:1  import { open } from './a'; // see other.ts:9  of it
fix: read those lines
strings that spell the name, not renamed (6):
- use.ts:7  it('open');
- +5 more
left as they are, proven to mean another symbol of the name (1):
- use.ts:9
`;

describe('bin/qa renames', () => {
  it('reads what a preview writes, and what it lists', () => {
    const preview = parsePreview(PREVIEW);
    expect([...preview.written]).toEqual(['a.ts:1', 'use.ts:4']);
    expect([...preview.open]).toEqual(['use.ts:1']);
    expect([preview.applies, preview.cut]).toEqual([false, false]);
  });

  it('knows an answer that applies, and a list that is cut', () => {
    const one = 'status: preview\nsummary: open → zz (a.ts:1): 1 edit in 1 file planned';
    expect(parsePreview(one).applies).toBe(true);
    expect(parsePreview(one.replace('preview', 'refused')).applies).toBe(false);
    const open = 'unexplained uses of the name, no edge says what they mean (9):';
    expect(parsePreview(`${one}\n\n${open}\n- +7 more\n`).cut).toBe(true);
    const long = '[truncated: 6665 more chars over the answer budget; page or narrow the query]';
    expect(parsePreview(`${one}\n--- a/a.ts\n@@ -1,9 +1,9 @@\n-open\n${long}\n`).cut).toBe(true);
  });

  it('knows the lists to read by the titles that ulsp gives them', async () => {
    const files = [
      'engine/src/mcp/tools/rename_accessors.cpp',
      'engine/src/mcp/tools/rename_otherwise.cpp',
      'engine/src/mcp/tools/rename_sites.cpp',
    ].map((file) => Bun.file(`${REPO_ROOT}/${file}`).text());
    const written = (await Promise.all(files)).join('\n');
    expect(OPEN.filter((title) => !written.includes(`"${title}`))).toEqual([]);
  });

  const occurrence = (line: number, text: string, symbol: string, roles = 0) => {
    const character = text.indexOf('open');
    return { line, character, end: character + 4, symbol, roles };
  };
  const own = 'p a.ts/open().';
  const other = 'p b.ts/open().';
  const base = 'p c.ts/Base#open().';
  const texts = {
    'a.ts': 'function open() {}',
    'c.ts': 'class Base { open() {} }',
    'use.ts': 'import { open } from "a";\nopen();\nb.open();\nbase.open();\nany.open();',
  };
  const index: ScipIndex = {
    documents: [
      { path: 'a.ts', encoding: 'utf-16', occurrences: [occurrence(0, texts['a.ts'], own, 1)] },
      { path: 'c.ts', encoding: 'utf-16', occurrences: [occurrence(0, texts['c.ts'], base, 1)] },
      {
        path: 'use.ts',
        encoding: 'utf-16',
        occurrences: [own, own, other, base].map((symbol, line) =>
          occurrence(line, texts['use.ts'].split('\n')[line] as string, symbol),
        ),
      },
    ],
    implementations: new Map([[own, [base]]]),
  };
  const source = new Map(Object.entries(texts));
  const lines = linesOf(index, source);
  const [subject] = subjects(index, source, lines, families(index, source));
  const judged = (written: string[], open: string[] = [], cut = false) =>
    subject &&
    judge(
      subject,
      { written: new Set(written), open: new Set(open), applies: true, cut, summary: '' },
      lines,
    );
  const all = ['a.ts:1', 'c.ts:1', 'use.ts:1', 'use.ts:2', 'use.ts:4'];

  it('asks of what one file defines once, and where it stands with what it overrides', () => {
    const { own: places, ...rest } = subject ?? {};
    expect(rest).toEqual({ name: 'open', path: 'a.ts', line: 1, symbol: own });
    expect([...(places ?? [])].sort()).toEqual(all);
  });

  it('goes on with the definition that it meant where the answer asks which', () => {
    const text =
      'Candidates:\n- function open (a.ts:9) #8a16a7, used 1 time\n- function open.open (a.ts:1) #5316f4';
    expect(subject && handleAt(text, subject)).toBe('#5316f4');
    expect(subject && handleAt(PREVIEW, subject)).toBeUndefined();
  });

  it('tells a wrong line, one that nobody told of, and one that is open without need', () => {
    expect(judged(all)).toEqual({ wrong: [], silent: [], needless: [] });
    expect(judged(['a.ts:1', 'c.ts:1', 'use.ts:2', 'use.ts:3'], ['use.ts:1', 'use.ts:4'])).toEqual({
      ...{ wrong: ['use.ts:3'], silent: [], needless: ['use.ts:1', 'use.ts:4'] },
    });
    expect(judged(['a.ts:1'])?.silent.sort()).toEqual(all.slice(1));
    expect(judged(['a.ts:1'], [], true)?.silent).toEqual([]);
    expect(judged([])?.silent).toEqual([]); // it knows no such symbol, and says so
  });

  const defining = (...symbols: string[]) => ({
    path: 'all.py',
    encoding: 'utf-16' as const,
    occurrences: symbols.map((symbol, line) => ({ line, character: 0, end: 1, symbol, roles: 1 })),
  });

  it('knows a class by its constructor, and those that override the same by each other', () => {
    const family = families({
      documents: [defining('Base#run().', 'Other#run().')],
      implementations: new Map([
        ['A#run().', ['Base#run().']],
        ['B#run().', ['Base#run().', 'Other#run().']],
      ]),
    });
    expect(family('A#run().')).toBe(family('Other#run().'));
    expect(family('A#`<constructor>`().')).toBe(family('A#'));
    expect(family('A#')).not.toBe(family('B#'));
  });

  it('makes no family of a base that is not here, nor of a class and its own', () => {
    const family = families({
      documents: [defining('Migration#', '0002/Migration#', 'Port#open().')],
      implementations: new Map([
        ['A#setUp().', ['lib TestCase#setUp().']],
        ['B#setUp().', ['lib TestCase#setUp().']],
        ['0001/Migration#', ['Migration#']],
        ['0001/Migration#`<constructor>`().', ['Migration#']],
        // Of a class in a function; the next file has another `local 1`.
        ['local 1', ['Migration#', '0002/Migration#', 'Port#open().']],
      ]),
    });
    expect(family('A#setUp().')).not.toBe(family('B#setUp().'));
    expect(family('0001/Migration#')).not.toBe(family('Migration#'));
    expect(family('0002/Migration#')).not.toBe(family('Migration#'));
    expect(family('local 1')).not.toBe(family('Port#open().'));
  });

  it('knows what a file hands on by its name, and no shorthand of an object', () => {
    const text = 'export { open } from "a";\nconst o = { open };';
    const [first, second] = text.split('\n') as [string, string];
    const both = (line: number, code: string, symbol: string) => occurrence(line, code, symbol, 0);
    const documents = [
      {
        path: 'hub.ts',
        encoding: 'utf-16' as const,
        occurrences: [
          ...[own, 'p hub.ts/open.'].map((symbol) => both(0, first, symbol)),
          ...['p hub.ts/o.', 'p hub.ts/key.'].map((symbol) => both(1, second, symbol)),
        ],
      },
    ];
    const family = families({ documents }, new Map([['hub.ts', text]]));
    expect(family('p hub.ts/open.')).toBe(family(own));
    expect(family('p hub.ts/o.')).not.toBe(family('p hub.ts/key.'));
  });

  it('says nothing of an import that the index could not follow', () => {
    const text = "import { open } from '~/a';\nopen();\nconst shut = 1;\nz.open();";
    const [first, second, third, last] = text.split('\n') as [string, string, string, string];
    const shut = { line: 2, character: third.indexOf('shut'), end: third.indexOf('shut') + 4 };
    const documents = [
      {
        path: 'lost.ts',
        encoding: 'utf-16' as const,
        occurrences: [
          occurrence(0, first, 'local 1', 1),
          occurrence(1, second, 'local 1'),
          { ...shut, symbol: 'local 2', roles: 1 },
          occurrence(3, last, 'local 3'),
        ],
      },
    ];
    const found = linesOf({ documents }, new Map([['lost.ts', text]]));
    expect([...found.keys()]).toEqual(['lost.ts:3']);
  });

  it('says nothing of the key of an object, whatever type that is written for', () => {
    const text = 'const o = { open: 1 };\nb.open();';
    const [first, second] = text.split('\n') as [string, string];
    const occurrences = [
      occurrence(0, first, 'p hub.ts/open0:', 1),
      occurrence(1, second, 'p b.ts/open().', 0),
    ];
    const documents = [{ path: 'hub.ts', encoding: 'utf-16' as const, occurrences }];
    expect([...linesOf({ documents }, new Map([['hub.ts', text]])).keys()]).toEqual(['hub.ts:2']);
  });

  it('has no opinion where the index has none', () => {
    expect(judged([...all, 'use.ts:5'])).toEqual({ wrong: [], silent: [], needless: [] });
  });
});
