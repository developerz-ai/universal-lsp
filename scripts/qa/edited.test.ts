import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, readFileSync, rmSync } from 'node:fs';
import { join } from 'node:path';

import { scratchDir } from '../lib/scratch.ts';
import {
  changedText,
  commentFor,
  defectsOf,
  difference,
  drawnPlaces,
  editedProject,
  plain,
  report,
} from './edited.ts';

setDefaultTimeout(60_000);

let dir: string;
beforeEach(() => {
  dir = scratchDir('ulsp-edited-test-').dir;
});
afterEach(() => rmSync(dir, { recursive: true, force: true }));

const SOURCE = 'def open\nend\n\nopen\n';

/**
 * A language server of a few lines. It answers each question with the line that it is about, and
 * `wrongly`, an expression over `method`, `text` and `was` (the texts before), makes that another one.
 */
async function server(wrongly = 'false'): Promise<string> {
  const path = join(dir, 'ulsp');
  await Bun.write(
    path,
    `#!${process.execPath}
let buf = Buffer.alloc(0), text = '', was = [];
const send = (body) => { const json = JSON.stringify({ jsonrpc: '2.0', ...body }); process.stdout.write('Content-Length: ' + Buffer.byteLength(json) + '\\r\\n\\r\\n' + json); };
const offset = ({ line, character }) => text.split('\\n').slice(0, line).join('\\n').length + (line > 0 ? 1 : 0) + character;
process.stdin.on('data', (chunk) => {
  buf = Buffer.concat([buf, chunk]);
  for (;;) {
    const head = buf.indexOf('\\r\\n\\r\\n');
    if (head < 0) return;
    const length = Number(/Content-Length: (\\d+)/.exec(buf.subarray(0, head).toString())[1]);
    if (buf.length < head + 4 + length) return;
    const { id, method, params } = JSON.parse(buf.subarray(head + 4, head + 4 + length).toString());
    buf = buf.subarray(head + 4 + length);
    if (method === 'textDocument/didOpen') { text = params.textDocument.text; was = []; }
    if (method === 'textDocument/didChange') for (const { range, text: its } of params.contentChanges) {
      was.push(text);
      text = text.slice(0, offset(range.start)) + its + text.slice(offset(range.end));
    }
    if (id === undefined) continue;
    if (method === 'ulsp/settle') { send({ id, result: { settled: true } }); continue; }
    const line = params.position ? text.split('\\n')[params.position.line] : undefined;
    if (method === 'textDocument/rename' && line === 'end') { send({ id, error: { code: -32803, message: 'a keyword' } }); continue; }
    if (method === 'textDocument/prepareCallHierarchy') { send({ id, result: [{ name: line }] }); continue; }
    const wrong = ${wrongly};
    send({ id, result: method === 'initialize' ? {} : { line: wrong ? 'another' : line ?? params.item, version: was.length } });
  }
});
`,
  );
  chmodSync(path, 0o755);
  return path;
}

async function edited(wrongly?: string) {
  const root = join(dir, 'project');
  await Bun.write(join(root, 'till.rb'), SOURCE);
  await Bun.write(join(root, 'notes.txt'), 'open\n'); // nobody knows how a comment is written there
  const run = await editedProject(await server(wrongly), root, { files: 9, places: 9, seed: '1' });
  expect(readFileSync(join(root, 'till.rb'), 'utf8')).toBe(SOURCE);
  return run;
}

describe('bin/qa edited', () => {
  it('asks about each place before and after the comment, and is green where nothing changes', async () => {
    const run = await edited();
    expect(run).toMatchObject({ files: 1, places: 4, changed: [] });
    // 13 questions, and the two about who calls it and what it calls.
    expect([run.asked, run.said]).toEqual([4 * 15, 4 * 15]);
    expect(defectsOf('shop', run)).toEqual([]);
  });

  it('names the place, the question and what differs', async () => {
    const run = await edited("method === 'textDocument/hover' && text.includes('# a note')");
    expect(run.changed).toHaveLength(4);
    expect(changedText(run.changed)).toContain(
      'till.rb:4:1 open, textDocument/hover\n  - line: "open"\n  + line: "another"\n',
    );
    expect(defectsOf('shop', run)).toEqual([
      'shop: a comment at the end of the file changed 4 answers',
    ]);
    expect(report(new Map([['shop', run]]))).toContain('| hover 4 |');
  });

  it('says where the answer does not come back without the comment', async () => {
    const run = await edited("method === 'callHierarchy/incomingCalls' && was.length > 0");
    expect(run.changed.map(({ comesBack }) => comesBack)).toEqual(Array(4).fill(false));
    expect(defectsOf('shop', run)[0]).toEndWith('4 answers, and 4 are not as before without it');
  });

  it('fails where the server ends, with what it was asked about', async () => {
    const run = await edited(
      "method === 'textDocument/rename' && was.length > 0 && process.exit(3)",
    );
    const [only, ...more] = defectsOf('shop', run);
    expect(only).toStartWith('shop till.rb: LSP textDocument/rename: the server ended: exit 3');
    expect(more).toEqual(['shop: no answer had anything in it, so nothing was compared']);
  });
});

describe('what is asked about, and how it is compared', () => {
  it('draws names by the seed, and knows how a comment begins', () => {
    const text = 'one two(three, 4) + _five';
    const all = drawnPlaces(text, 99, 'a');
    expect([...all].sort((a, b) => a - b)).toEqual([0, 4, 8, 20]);
    expect(drawnPlaces(text, 2, 'a')).toEqual(all.slice(0, 2));
    expect(commentFor('a/b.py', 'x')).toBe('\n# a note\n');
    expect(commentFor('a/b.ts', 'x\n')).toBe('// a note\n');
    expect(commentFor('a/b.json', '{}')).toBeUndefined();
  });

  it('takes no order and no version for a difference, and shows only what one of them has', () => {
    const one = plain({ version: 1, changes: [{ b: 2, a: 1 }, { a: 3 }] });
    expect(plain({ changes: [{ a: 3 }, { a: 1, b: 2 }], version: 2 })).toEqual(one);
    expect(difference(one, plain({ changes: [{ a: 3 }] }))).toEqual(['- changes: {"a":1,"b":2}']);
    // Twice the same is not once.
    expect(difference(plain(['x', 'x']), plain(['x']))).toEqual(['- "x"']);
  });
});
