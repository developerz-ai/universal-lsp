import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, existsSync, mkdirSync, readFileSync, rmSync } from 'node:fs';
import { join } from 'node:path';

import { scratchDir } from '../lib/scratch.ts';
import {
  type Compared,
  defectsOf,
  differences,
  mostUsed,
  newNameOf,
  type Outcome,
  onlyIn,
  report,
  sweepMain,
  sweepProject,
  unfinished,
} from './sweep.ts';
import { changedLines, ProjectCopy } from './sweep-copy.ts';

setDefaultTimeout(60_000);

let dir: string;
beforeEach(() => {
  dir = scratchDir('ulsp-sweep-test-').dir;
});
afterEach(() => rmSync(dir, { recursive: true, force: true }));

const TILL = 'class Till\n  def open\n  end\nend\n';
const USE = 'Till.new.open\nputs 1\nTill.new.open # again\n';

/** A project of two files. */
async function project(): Promise<string> {
  await Bun.write(join(dir, 'project/till.rb'), TILL);
  await Bun.write(join(dir, 'project/lib/use.rb'), USE);
  return join(dir, 'project');
}

interface Ways {
  /** Lines of lib/use.rb that it does not write. */
  misses?: number[];
  /** Names that it refuses to rename. */
  refuses?: string[];
  /** Calls that the time cuts, before the first whole answer. */
  cut?: number;
  /** Writes one file, and says nothing of it: where it applies, or where it refuses. */
  secretly?: boolean;
  dies?: boolean;
}

/** A ulsp of a few lines that renames by the word, in the ways of `ways`. */
async function fake(version: string, ways: Ways = {}): Promise<string> {
  const path = join(dir, `ulsp-${version}`);
  const script = `#!${process.execPath}
import { readFileSync, writeFileSync } from 'node:fs';
const ways = ${JSON.stringify(ways)};
const [verb, ...args] = process.argv.slice(2);
if (verb === '--version') console.log('${version}');
if (verb === 'export') {
  const nodes = [['class', 'Till', 1], ['method', 'Till.open', 2], ['method', 'Till.shut', 9]];
  const rows = nodes.map(([kind, name, line], id) => ({ type: 'node', id, kind, name, path: 'till.rb', line }));
  for (const to of [0, 0, 1]) rows.push({ type: 'edge', from: 0, to, kind: 'calls', certain: true });
  writeFileSync(args[1], rows.map((row) => JSON.stringify(row) + '\\n').join(''));
}
let cut = ways.cut ?? 0;
if (verb === 'serve') for await (const line of console) {
  const { id, method, params } = JSON.parse(line);
  if (id === undefined) continue;
  const answer = (text) => console.log(JSON.stringify({ jsonrpc: '2.0', id, result: { content: [{ type: 'text', text }] } }));
  if (method === 'initialize') { answer(''); continue; }
  if (params.name === 'settle') { answer('status: ok\\nindex: epoch 1 · pending 0 files'); continue; }
  if (ways.dies) process.exit(3);
  const { handle, new_name, apply } = params.arguments;
  const old = handle.split(/[:.]/).at(-1);
  if (cut-- > 0) { answer('status: refused\\nsummary: 3 files not read to the end\\nfix: ask again: the search goes on where it stopped'); continue; }
  if (ways.secretly) writeFileSync('lib/use.rb', readFileSync('lib/use.rb', 'utf8').replace('puts', 'print'));
  if (ways.refuses?.includes(old)) { answer('status: refused\\nsummary: ' + old + ' is not to be had; nothing was written'); continue; }
  const files = ['till.rb', 'lib/use.rb'].filter((file) => {
    const text = readFileSync(file, 'utf8');
    const now = text.split('\\n').map((each, i) =>
      file === 'lib/use.rb' && ways.misses?.includes(i + 1) ? each : each.replace(new RegExp('\\\\b' + old + '\\\\b'), new_name)).join('\\n');
    if (apply && now !== text) writeFileSync(file, now);
    return now !== text;
  });
  answer('status: ' + (apply ? 'applied' : 'preview') + '\\nsummary: ' + old + ': ' + (apply ? 'wrote' : '') + ' 3 edits in ' + files.length + ' files' + (apply ? '' : ' planned; nothing written'));
}
`;
  await Bun.write(path, script);
  chmodSync(path, 0o755);
  return path;
}

const sweep = async (before: Ways, now: Ways) =>
  sweepProject(
    await project(),
    { before: await fake('1.7.0', before), now: await fake('1.8.0', now) },
    10,
  );
const VERSIONS = ['1.7.0', '1.8.0'] as const;

describe('bin/qa sweep', () => {
  it('renames what is used most, by both on copies, and finds the line that one of them lost', async () => {
    const compared = await sweep({}, { misses: [3] });
    expect(compared.map(({ subject }) => [subject.name, subject.uses])).toEqual([
      ['Till', 2],
      ['Till.open', 1],
    ]);
    expect(defectsOf('shop', compared)).toEqual([]);
    const text = differences(compared, VERSIONS);
    expect(text).toContain(
      'till.rb:Till.open (method, 1 uses) → zorkle\n' +
        '  1.7.0 writes 3 lines in 2 files\n' +
        '  1.8.0 writes 2 lines in 2 files\n' +
        '  only 1.7.0, 1:\n    lib/use.rb:3  Till.new.zorkle # again\n',
    );
    // Each rename began from the project as it is: no line has the new names of two.
    expect(text).not.toMatch(/Zorkle.*zorkle/);
    const row =
      report(new Map([['shop', compared]]), VERSIONS)
        .split('\n')
        .at(-1) ?? '';
    expect(row.replace(/ +/g, ' ')).toMatch(
      /^\| shop \| 2 \| 2 \| 0 \| 0 \| 2 \| 0 \| \d+ → \d+ \|$/,
    );
    // Nothing of the project itself is written.
    expect(readFileSync(join(dir, 'project/till.rb'), 'utf8')).toBe(TILL);
    expect(readFileSync(join(dir, 'project/lib/use.rb'), 'utf8')).toBe(USE);
  });

  it('tells a name that only one of them can rename, with what the other says', async () => {
    const compared = await sweep({}, { refuses: ['Till'] });
    expect(defectsOf('shop', compared)).toEqual([]);
    expect(differences(compared, VERSIONS)).toBe(
      'till.rb:Till (class, 2 uses) → Zorkle\n  1.7.0 writes 3 lines in 2 files\n' +
        '  1.8.0 writes nothing: Till is not to be had; nothing was written\n',
    );
  });

  it('asks again where the time cut an answer, and gives up on one that never ends', async () => {
    const compared = await sweep({ cut: 3 }, {});
    expect(compared[0]?.before).toMatchObject({ calls: 5, files: 2 });
    expect(differences(compared, VERSIONS)).toBe('');
    const never = await sweep({}, { cut: 1000 });
    expect(never[0]?.now).toMatchObject({ wrote: null, summary: '3 files not read to the end' });
  });

  it('fails where nothing was written by both, or there was nothing to rename', async () => {
    const compared = await sweep({ refuses: ['open'] }, { refuses: ['Till'] });
    const [only, ...more] = defectsOf('shop', compared);
    expect(only).toStartWith(
      'shop: none of 2 renames was written by both, so nothing is compared.',
    );
    expect(more).toEqual([]);
    expect(defectsOf('shop', [])).toHaveLength(1);
  });

  it('holds what an answer says to what stands on the disk', async () => {
    const refused = await sweep({}, { refuses: ['Till', 'open'], secretly: true });
    expect(defectsOf('shop', refused)[0]).toBe(
      'shop till.rb:Till: it says that nothing was written, and 1 files were: lib/use.rb',
    );
    const more = await sweep({ misses: [1, 3], secretly: true }, {});
    expect(defectsOf('shop', more)[0]).toBe(
      'shop till.rb:Till: the older one: it says that it wrote 1 files, and 2 are changed',
    );
  });

  it('says which rename ended the server', async () => {
    await expect(sweep({}, { dies: true })).rejects.toThrow(
      'rename till.rb:Till: the server ended',
    );
  });

  it('compares no binary with itself, and refuses what is no version and no file', async () => {
    const one = await fake('1.8.0');
    const given = process.env.ULSP_BIN;
    process.env.ULSP_BIN = one;
    try {
      await expect(sweepMain(['--against', one])).rejects.toThrow('are one binary');
      await expect(sweepMain(['--against', `${dir}/none`])).rejects.toThrow('no such file, and no');
      await expect(sweepMain([])).rejects.toThrow('needs --against');
      await expect(sweepMain(['nowhere', '--against', one])).rejects.toThrow('no project nowhere');
    } finally {
      if (given === undefined) delete process.env.ULSP_BIN;
      else process.env.ULSP_BIN = given;
    }
  });
});

describe('what is renamed, and to what', () => {
  it('is what certain edges use most, each name once and not all of one kind', async () => {
    const file = join(dir, 'graph.jsonl');
    const names = ['A', 'a.one', 'a.two', 'b.one', 'c.[]', 'd', 'A'];
    const rows: object[] = names.map((name, id) => ({
      ...{ type: 'node', id, name, path: 'a.ts', line: id + 1 },
      kind: name === 'A' ? 'class' : 'method',
    }));
    const used = [3, 9, 8, 7, 99, 1, 2];
    for (const [to, n] of used.entries())
      for (let i = 0; i < n; i++) rows.push({ type: 'edge', to, kind: 'calls', certain: true });
    rows.push(...Array(50).fill({ type: 'edge', to: 5, kind: 'calls_candidate', certain: false }));
    rows.push(...Array(50).fill({ type: 'edge', to: 5, kind: 'contains', certain: true }));
    await Bun.write(file, rows.map((row) => `${JSON.stringify(row)}\n`).join(''));
    const drawn = await mostUsed(file, 6);
    expect(drawn.map(({ name, uses }) => `${name} ${uses}`)).toEqual(['a.one 9', 'a.two 8', 'A 3']);
  });

  it('keeps what the spelling of a name means', () => {
    const names = ['add', 'Store.add', 'HttpContext', '_private', 'A::MAX_SIZE', '__Init', 'T'];
    expect(names.map(newNameOf)).toEqual(
      ['zorkle', 'zorkle', 'Zorkle', '_zorkle', 'ZORKLE', '__Zorkle', 'Zorkle'], // biome-ignore format: in one line, as above
    );
  });

  it('knows an answer that goes on from one that is over', () => {
    for (const more of [
      'fix: settle, then ask again',
      'nothing was written; ask again',
      'retry: after the fix, settle, then the same call goes on from here',
    ])
      expect({ more, unfinished: unfinished(more) }).toEqual({ more, unfinished: true });
    for (const over of [
      'names 3 definitions, and this is about one: ask again with its handle',
      'fix: to ask again changes nothing: rename it by hand',
      '3 edits in 2 files planned; nothing written; the same call with apply:true writes it',
    ])
      expect({ over, unfinished: unfinished(over) }).toEqual({ over, unfinished: false });
  });
});

describe('what a rename wrote', () => {
  it('is the lines that differ, and a file with more of them is told', () => {
    expect(changedLines('a\nb\n', 'a\n  c\n')).toEqual([[2, 'c']]);
    expect(changedLines('a\nb', 'a\nb\n')).toBeUndefined();
  });

  it('is seen though the file has its old time, and is taken back, new files too', async () => {
    const source = await project();
    mkdirSync(join(source, '.git'));
    await Bun.write(join(source, '.git/index'), 'theirs');
    const copy = await ProjectCopy.of(source, join(dir, 'copy'));
    expect(copy.written().files).toEqual([]);
    await Bun.write(join(copy.root, 'till.rb'), TILL.replace('open', 'shut'));
    await Bun.write(join(copy.root, 'new/a.rb'), '1');
    rmSync(join(copy.root, 'lib/use.rb'));
    const { files, lines, otherwise } = copy.written();
    expect(files).toEqual(['lib/use.rb', 'new/a.rb', 'till.rb']);
    expect([...lines]).toEqual([['till.rb:2', 'def shut']]);
    expect(otherwise).toEqual(['lib/use.rb is gone', 'new/a.rb is new']);
    copy.restore(files);
    expect(copy.written().files).toEqual([]);
    expect(readFileSync(join(copy.root, 'lib/use.rb'), 'utf8')).toBe(USE);
    expect(existsSync(join(copy.root, 'new/a.rb'))).toBe(false);
  });

  it('is another line where both wrote it otherwise', () => {
    const wrote = (text: string): Outcome => ({
      ...{ wrote: new Map([['a.ts:1', text]]), files: 1, summary: '', calls: 1, ms: 1 },
    });
    const one: Compared = {
      subject: { name: 'a', path: 'a.ts', line: 1, kind: 'method', uses: 1 },
      before: wrote('zorkle(zorkle)'),
      now: wrote('zorkle(a)'),
    };
    expect(onlyIn(one.now, one.before)).toEqual(['a.ts:1  zorkle(a)']);
    expect(differences([one], VERSIONS)).toContain('only 1.7.0, 1:\n    a.ts:1  zorkle(zorkle)\n');
  });
});
