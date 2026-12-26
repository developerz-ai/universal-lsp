import { describe, expect, test } from 'bun:test';
import { writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { scratchDir } from '../lib/scratch.ts';
import { type Found, lost, lostText, symbolsOf } from './big-lost.ts';

const at = (line: number, name = `f${line}`): Found => ({ kind: 'function', name, line });

describe('what only the older binary finds', () => {
  test('a loss in one file is told, whatever another gained', () => {
    const before = new Map([
      ['a.h', [at(1), at(2), at(3)]],
      ['b.h', [at(1)]],
    ]);
    const now = new Map([
      ['a.h', [at(2)]],
      ['b.h', [at(1), at(2), at(3), at(4)]],
    ]);
    expect(lost(before, now)).toEqual([{ path: 'a.h', before: 3, now: 1, gone: [at(1), at(3)] }]);
  });

  test('a file that is not indexed any more is a loss, though it had no symbol', () => {
    expect(lost(new Map([['a.md', []]]), new Map())).toEqual([
      { path: 'a.md', before: 0, now: null, gone: [] },
    ]);
  });

  test('a symbol of another name on the line is a better reading, not a loss of that line', () => {
    const before = new Map([['a_test.cc', [at(5, 'TEST'), at(6, 'builder')]]]);
    const now = new Map([['a_test.cc', [at(5, 'Till.Opens')]]]);
    expect(lost(before, now)[0]?.gone).toEqual([at(6, 'builder')]);
  });

  test('the largest loss is first, and the text names each line', () => {
    const before = new Map([
      ['a.h', [at(1)]],
      ['b.h', [at(1), at(9)]],
    ]);
    const files = lost(before, new Map([['a.h', []]]));
    expect(files.map((f) => f.path)).toEqual(['b.h', 'a.h']);
    expect(lostText(files)).toBe(
      'b.h: 2 -> not indexed\n  b.h:1 function f1\n  b.h:9 function f9\n' +
        'a.h: 1 -> 0\n  a.h:1 function f1\n',
    );
  });

  test('the export is read to its first edge', async () => {
    using scratch = scratchDir('big-lost-');
    const file = join(scratch.dir, 'graph.jsonl');
    writeFileSync(
      file,
      '{"type":"node","kind":"file","name":"a.h","path":"a.h","line":1}\n' +
        '{"type":"node","kind":"function","name":"f2","path":"a.h","line":2}\n' +
        '{"type":"node","kind":"package","name":"shop","path":"","line":0}\n' +
        '{"type":"edge","from":0,"to":1}\nnot read\n',
    );
    expect(await symbolsOf(file)).toEqual(new Map([['a.h', [at(2)]]]));
  });

  test('a line ends at a newline alone, not at a line separator that a name holds', async () => {
    using scratch = scratchDir('big-lost-');
    const file = join(scratch.dir, 'graph.jsonl');
    const names = ['\u2028 line separator', '\u2029 paragraph separator'];
    writeFileSync(
      file,
      names
        .map((name) => `{"type":"node","kind":"function","name":"${name}","path":"a.ts","line":2}`)
        .join('\n'),
    );
    expect(await symbolsOf(file)).toEqual(new Map([['a.ts', names.map((name) => at(2, name))]]));
  });
});
